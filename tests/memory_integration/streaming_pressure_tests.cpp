/** @file @brief Checked payloads and logical admission across a failed replacement read. */
#include <atlas/memory/runtime_resource.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <gtest/gtest.h>

namespace atlas::memory::tests
{
namespace
{
using namespace atlas::streaming;

/// @brief Keep the first consumer alive and perturb only the next acquisition.
struct pressure_resource
{
    runtime_resource storage{{true}};  ///< Successful payloads only.
    std::stop_source stop;             ///< Cancel at a deterministic allocation boundary.
    std::atomic<unsigned> attempts{0}; ///< Independent of successful allocations.
    bool refuse{};                     ///< Return null instead of cancelling after allocation.

    /// @brief No allocation for the injected refusal or for rejected admission.
    void* try_acquire(std::size_t size, std::size_t alignment) noexcept
    {
        const auto second = ++attempts == 2;
        if (second && refuse)
        {
            return nullptr;
        }

        auto* data = storage.try_acquire(size, alignment);
        if (second)
        {
            stop.request_stop();
        }

        return data;
    }

    /// @brief Keep accounting active through the last retained consumer.
    void release(void* data, std::size_t size, std::size_t alignment) noexcept
    {
        storage.release(data, size, alignment);
    }
};

/// @brief Exercise the same retry contract after cancellation or allocation refusal.
class streaming_pressure_tests : public testing::TestWithParam<read_errc>
{
};

/// @brief A failed second read releases only its own charge and permits an exact-fit retry.
TEST_P(streaming_pressure_tests, retained_payload_survives_failure_retry_and_shutdown)
{
    constexpr std::size_t bytes = 4096;
    const auto provider = std::make_shared<pressure_resource>();
    provider->refuse = GetParam() == read_errc::out_of_memory;
    const auto input = std::make_shared<const asset_bytes>(bytes, std::uint8_t{37});
    std::shared_ptr<const asset_bytes> first;
    std::shared_ptr<const asset_bytes> retry;
    std::atomic<bool> unexpected{false};
    jobs::job_system pool{2};
    asset_streamer source{pool,
                          {{"data", memory_asset{input}}},
                          {.max_read_bytes = bytes, .max_resident_bytes = 2 * bytes},
                          provider};
    const auto retain = [](auto& destination)
    {
        return [&destination](const read_result& result)
        {
            if (const auto* value = std::get_if<std::shared_ptr<const asset_bytes>>(&result))
            {
                destination = *value;
            }
        };
    };
    const read_request request{"data", 0, bytes};
    ASSERT_TRUE(source.read(request, retain(first)).get().delivered());
    ASSERT_TRUE(first);
    const auto failure =
        source.read(request, retain(retry), {.cancellation = provider->stop.get_token()}).get();
    ASSERT_TRUE(failure.delivered());
    EXPECT_EQ(failure.failure, GetParam());
    pool.wait_idle();
    EXPECT_FALSE(retry);
    EXPECT_EQ(source.statistics().resident_bytes, bytes);
    EXPECT_EQ(source.statistics().peak_resident_bytes, 2 * bytes);
    const auto failed = provider->storage.statistics();
    EXPECT_EQ(failed.live_requested_bytes, bytes);
    EXPECT_EQ(failed.peak_requested_bytes, provider->refuse ? bytes : 2 * bytes);
    EXPECT_EQ(failed.deallocation_calls, provider->refuse ? 0U : 1U);

    ASSERT_TRUE(source.read(request, retain(retry)).get().delivered());
    ASSERT_TRUE(retry);
    const auto denied = source.try_read({"data", 0, 1},
                                        [&](const read_result&)
                                        {
                                            unexpected = true;
                                        });
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(*denied.error_if(), admission_errc::resident_limit);
    EXPECT_TRUE(source.shutdown());
    pool.shutdown();
    EXPECT_FALSE(unexpected.load());
    EXPECT_EQ(provider->attempts.load(), 3U);
    EXPECT_EQ(*first, *input);
    EXPECT_EQ(*retry, *input);
    EXPECT_NE(first, retry);
    EXPECT_EQ(provider->storage.statistics().live_requested_bytes, 2 * bytes);
    first.reset();
    EXPECT_EQ(source.statistics().resident_bytes, bytes);
    retry.reset();
    EXPECT_EQ(source.statistics().resident_bytes, 0U);
    const auto drained = provider->storage.statistics();
    EXPECT_EQ(drained.live_requested_bytes, 0U);
    EXPECT_EQ(drained.peak_requested_bytes, 2 * bytes);
    EXPECT_EQ(drained.allocation_calls, provider->refuse ? 2U : 3U);
    EXPECT_EQ(drained.deallocation_calls, drained.allocation_calls);
}

INSTANTIATE_TEST_SUITE_P(payload, streaming_pressure_tests,
                         testing::Values(read_errc::cancelled, read_errc::out_of_memory));
} // namespace
} // namespace atlas::memory::tests
