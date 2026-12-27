/** @file @brief Ready-job acquisition, cancellation and retained byte accounting. */
#include "image_test_support.hpp"
#include <algorithm>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui_images/image_renderer.hpp>
#include <semaphore>

namespace atlas::ui_images::tests
{
/// @brief Decoding publishes intrinsic dimensions and old frames keep their budget charge.
TEST_F(cache_test, ReadyPixelsRemainChargedUntilTheLastFrameIsReleased)
{
    const auto admitted_key = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    const auto pending = cache.snapshot();
    EXPECT_EQ(pending.find(key)->status, image_status::pending);
    EXPECT_EQ(intrinsic_size(*pending.find(key)), (ui::layout_extent{32, 32}));
    settle(key);
    auto ready = cache.snapshot();
    ASSERT_EQ(ready.find(key)->status, image_status::decoded);
    EXPECT_EQ(intrinsic_size(*ready.find(key)), (ui::layout_extent{1, 1}));
    ASSERT_TRUE(cache.release(key).has_value());
    EXPECT_EQ(cache.statistics().reserved_bytes, 4);
    ready = {};
    EXPECT_EQ(cache.statistics().reserved_bytes, 0);
}

/// @brief Cache cancellation cannot rewrite a retained render packet or a replay of its source.
TEST_F(cache_test, RetainedImageAndPaintSurviveRetirement)
{
    const auto admitted_key = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    ASSERT_NO_FATAL_FAILURE(settle(key));
    ui::element_tree tree;
    const auto target = tree.create();
    ui::paint_style style;
    style.fill = true;
    style.texture = key;
    tree.set_paint(target, style);
    tree.set_viewport({0, 0, 80, 60});
    const auto source = tree.snapshot();
    ui::layout_engine layout{workers.dispatcher()};
    ui::paint_engine paint{workers.dispatcher()};
    const frame_payload frame{paint.calculate(source, layout.calculate(source)), cache.snapshot()};
    ASSERT_EQ(frame.geometry().quads.size(), 1U);
    EXPECT_EQ(frame.geometry().quads.front().texture, key);
    ASSERT_TRUE(cache.release(key).has_value());
    tree.remove(target);
    EXPECT_EQ(cache.snapshot().find(key), nullptr);
    ASSERT_NE(frame.images.find(key), nullptr);
    EXPECT_EQ(frame.images.find(key)->status, image_status::decoded);
    EXPECT_EQ(intrinsic_size(*frame.images.find(key)), (ui::layout_extent{1, 1}));
    const auto replay = paint.calculate(source, layout.calculate(source));
    EXPECT_TRUE(std::ranges::equal(frame.geometry().quads, replay.quads()));
    EXPECT_EQ(frame.geometry().viewport, replay.viewport());
}

/// @brief Missing sources preserve the original error while cancellation suppresses decoded data.
TEST_F(cache_test, FailureAndCancellationRetainAnExplicitPlaceholderState)
{
    const auto admitted_bad = cache.request({"missing", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_bad.has_value());
    const auto bad = *admitted_bad.value_if();
    settle(bad);
    auto failure = cache.snapshot();
    const auto* missing = failure.find(bad);
    ASSERT_NE(missing, nullptr);
    EXPECT_EQ(missing->status, image_status::failed);
    EXPECT_EQ(missing->error
                  .value_or(renderer_content::content_error{
                      renderer_content::content_errc::invalid_request})
                  .acquisition,
              streaming::read_errc::not_found);
    const auto admitted_key = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    ASSERT_TRUE(cache.cancel(key).has_value());
    settle(key);
    EXPECT_EQ(cache.snapshot().find(key)->status, image_status::cancelled);
    EXPECT_FALSE(cache.snapshot().find(key)->pixels);
}

/// @brief Old retained pixels prevent silent quota reuse; released identities never recur.
TEST_F(cache_test, RetainedFramesEnforceAggregateAdmission)
{
    const auto admitted_first = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_first.has_value());
    const auto first = *admitted_first.value_if();
    const auto admitted_second = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_second.has_value());
    const auto second = *admitted_second.value_if();
    settle(first);
    settle(second);
    auto old = cache.snapshot();
    ASSERT_TRUE(cache.release(first).has_value());
    const auto denied = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(*denied.error_if(), image_cache_errc::byte_limit);
    old = {};
    const auto admitted_next = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_next.has_value());
    const auto next = *admitted_next.value_if();
    EXPECT_GT(next, second);
    EXPECT_FALSE(cache.cancel(first).has_value());
}

class gated_decoder final : public renderer_content::image_decoder
{
  public:
    mutable std::binary_semaphore entered{0}; ///< Decode-entry signal.
    mutable std::binary_semaphore release{0}; ///< Controlled release, with a diagnostic timeout.

    renderer_content::decoded_image decode(std::span<const std::uint8_t> bytes,
                                           const renderer_content::image_limits& limits,
                                           std::shared_ptr<std::pmr::memory_resource> memory,
                                           std::stop_token stop) const override
    {
        entered.release();
        if (!release.try_acquire_for(std::chrono::seconds{5}))
        {
            return renderer_content::decoded_image::failure(renderer_content::decode_errc::codec);
        }

        return pixel_decoder{}.decode(bytes, limits, std::move(memory), std::move(stop));
    } ///< Only the test deliberately parks a worker to exercise accepted-work ownership.
}; ///< Accepted callbacks retain this codec, including after an early assertion failure.

/// @brief Releasing a pending entry cannot return capacity while accepted decode still owns it.
TEST_F(cache_test, CancellationRetainsReservationUntilAcceptedWorkDrains)
{
    const auto decoder = std::make_shared<gated_decoder>();
    image_cache controlled{streamer, decoder, {2, 4}};
    const auto admitted_key = controlled.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    ASSERT_TRUE(decoder->entered.try_acquire_for(std::chrono::seconds{5}));
    ASSERT_TRUE(controlled.release(key).has_value());
    EXPECT_EQ(controlled.statistics().reserved_bytes, 4);
    const auto denied = controlled.request({"pixel", 0, 4}, {16, 4});
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(*denied.error_if(), image_cache_errc::byte_limit);
    decoder->release.release();
    workers.wait_idle();
    EXPECT_EQ(controlled.statistics().reserved_bytes, 0);
}

/// @brief Request/owner destruction leaves accepted callback resources alive until completion.
TEST_F(cache_test, DestructionCancelsWithoutBorrowingTheCacheFacade)
{
    const auto decoder = std::make_shared<gated_decoder>();
    std::weak_ptr<std::pmr::memory_resource> retained;
    {
        auto memory = std::make_shared<std::pmr::synchronized_pool_resource>();
        retained = memory;
        image_cache temporary{streamer, decoder, {1, 4}, memory};
        (void)temporary.request({"pixel", 0, 4}, {16, 4});
        ASSERT_TRUE(decoder->entered.try_acquire_for(std::chrono::seconds{5}));
    }
    EXPECT_FALSE(retained.expired());
    decoder->release.release();
    workers.wait_idle();
    EXPECT_TRUE(retained.expired());
}

/// @brief Configuration and key errors neither admit work nor modify owner-visible entries.
TEST_F(cache_test, InvalidAdmissionLeavesTheCacheUnchanged)
{
    EXPECT_FALSE((image_cache{streamer, {}}.valid()));
    EXPECT_FALSE((image_cache{streamer, std::make_shared<pixel_decoder>(), {0, 4}}.valid()));
    EXPECT_FALSE(cache.request({"pixel", 0, 4}, {0, 4}).has_value());
    EXPECT_FALSE(cache.release(0).has_value());
    EXPECT_EQ(cache.statistics().images, 0);
    EXPECT_EQ(cache.statistics().reserved_bytes, 0);
    EXPECT_TRUE(image_frame{}.entries().empty());
    EXPECT_EQ(image_frame{}.find(1), nullptr);
    EXPECT_FALSE(intrinsic_size({}, {-1, 0}));
}

/// @brief Live-entry quotas are independent of decoded byte quotas and restored on release.
TEST_F(cache_test, EntryQuotaIsExplicitAndReusableAfterRelease)
{
    image_cache bounded{streamer, std::make_shared<pixel_decoder>(), {1, 8}};
    const auto admitted_key = bounded.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    const auto denied = bounded.request({"pixel", 0, 4}, {16, 4});
    ASSERT_NE(denied.error_if(), nullptr);
    EXPECT_EQ(*denied.error_if(), image_cache_errc::entry_limit);
    ASSERT_TRUE(bounded.release(key).has_value());
    const auto admitted_next = bounded.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_next.has_value());
    const auto next = *admitted_next.value_if();
    EXPECT_GT(next, key);
}

/// @brief Worker misuse is rejected before mutable owner state is observed.
TEST_F(cache_test, WorkerCannotPollTheCoordinatorCache)
{
    auto work = workers.dispatcher().run({"cache.worker-misuse"}, &cache,
                                         [](jobs::job_context&, image_cache*& target)
                                         {
                                             EXPECT_FALSE(target->poll());
                                         });
    ASSERT_TRUE(work.wait_result().has_value());
    EXPECT_EQ(cache.statistics().images, 0);
}

class observing_resource final : public std::pmr::memory_resource
{
  public:
    std::function<void()>
        on_pixel_release; ///< Installed only after jobs drain and entries release.
  private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    } ///< Preserve the system allocation behavior.

    void do_deallocate(void* address, std::size_t bytes, std::size_t alignment) override
    {
        if (bytes == 4 && on_pixel_release)
        {
            on_pixel_release();
        }

        std::pmr::new_delete_resource()->deallocate(address, bytes, alignment);
    } ///< Observe the precise pixel free boundary, before actual deallocation.

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    } ///< No cross-resource deallocation.
}; ///< Per-test allocation observation, with no production instrumentation hook.

/// @brief Returning budget must follow pixel destruction, including the final alias destructor.
TEST_F(cache_test, LastPixelDeallocationStillOwnsItsBudgetCharge)
{
    auto memory = std::make_shared<observing_resource>();
    image_cache controlled{streamer, std::make_shared<pixel_decoder>(), {1, 4}, memory};
    const auto admitted_key = controlled.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (std::chrono::steady_clock::now() < deadline)
    {
        controlled.poll();
        if (controlled.snapshot().find(key)->status != image_status::pending)
        {
            break;
        }

        std::this_thread::yield();
    }

    workers.wait_idle();
    auto frame = controlled.snapshot();
    ASSERT_EQ(frame.find(key)->status, image_status::decoded);
    ASSERT_TRUE(controlled.release(key).has_value());
    std::size_t charge_at_free = 0;
    memory->on_pixel_release = [&]
    {
        charge_at_free = controlled.statistics().reserved_bytes;
    };
    frame = {};
    memory->on_pixel_release = {};
    EXPECT_EQ(charge_at_free, 4);
    EXPECT_EQ(controlled.statistics().reserved_bytes, 0);
}
} // namespace atlas::ui_images::tests
