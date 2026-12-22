/** @file @brief Frame/shutdown failures preserve original causes and complete handler cleanup. */
#include <atlas/render_host/render_loop.hpp>
#include <atomic>
#include <future>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::render_host::tests
{
/// @brief Main reads this record after joining the worker.
struct cleanup_record
{
    std::thread::id worker{}; ///< Captured during construction.
    int drains = 0;           ///< GPU work must be drained before shutdown.
    int shutdowns = 0;        ///< One explicit shutdown even when draining fails.
    bool destroyed = false;   ///< Final fallback cleanup follows shutdown.
};

/// @brief CPU payload storage may have independent ownership after its source facade disappears.
class payload final
{
};

using frames = frame_channel<payload>; ///< Failure cases use one typed queue.

/// @brief Fail at the requested phase and again during shutdown to test first-cause retention.
class failing_handler final : public frames::handler
{
  public:
    failing_handler(loop_phase phase, cleanup_record& record) : phase_(phase), record_(record)
    {
        record_.worker = std::this_thread::get_id();
    } ///< Bind through joined shutdown.

    ~failing_handler() override
    {
        EXPECT_EQ(record_.worker, std::this_thread::get_id());
        EXPECT_EQ(record_.shutdowns, 1);
        record_.destroyed = true;
    } ///< Main observes only after join.

    void render(const frames::snapshot&) override
    {
        EXPECT_EQ(record_.worker, std::this_thread::get_id());
        if (phase_ == loop_phase::render)
        {
            throw std::runtime_error("render failure");
        }
    } ///< Controlled frame failure.

    void drain() override
    {
        EXPECT_EQ(record_.worker, std::this_thread::get_id());
        ++record_.drains;
        if (phase_ == loop_phase::drain)
        {
            fail_cleanup();
        }
    } ///< Controlled drain failure.

    void shutdown() override
    {
        EXPECT_EQ(record_.worker, std::this_thread::get_id());
        EXPECT_EQ(record_.drains, 1);
        ++record_.shutdowns;
        fail_cleanup();
    } ///< Secondary failures cannot replace a render or drain failure.
  private:
    static void fail_cleanup()
    {
        throw std::runtime_error("shutdown failure");
    } ///< Identical diagnostics ensure phase attribution comes from the host.

    loop_phase phase_;       ///< Immutable boundary selection.
    cleanup_record& record_; ///< Test-owned through join.
};

/// @brief Parameterized facts keep shared ownership/cleanup assertions in one place.
class failure_test : public ::testing::TestWithParam<loop_phase>
{
};

/// @brief A render failure is never mistaken for successful CPU or GPU completion.
TEST_P(failure_test, propagates_original_cause_after_destruction)
{
    cleanup_record record;
    std::promise<void> release;
    const auto gate = release.get_future().share();
    frames::loop loop{[&]
                      {
                          EXPECT_EQ(gate.wait_for(std::chrono::seconds{5}),
                                    std::future_status::ready);
                          return std::make_unique<failing_handler>(GetParam(), record);
                      }};
    auto queued = std::make_shared<payload>();
    const std::weak_ptr<const payload> lifetime{queued};
    EXPECT_TRUE(loop.try_submit({7, {}}));
    EXPECT_TRUE(loop.try_submit({8, {}, std::move(queued)}));
    release.set_value();
    try
    {
        loop.stop_and_join(
            []
            {
                std::this_thread::yield();
            });
        FAIL() << "expected a controlled render lifecycle failure";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_EQ(std::string{error.what()},
                  GetParam() == loop_phase::render ? "render failure" : "shutdown failure");
    }

    EXPECT_TRUE(loop.finished());
    EXPECT_TRUE(record.destroyed);
    EXPECT_NE(record.worker, std::this_thread::get_id());
    EXPECT_EQ(record.shutdowns, 1);
    const auto cause = loop.outcome();
    ASSERT_NE(cause.error_if(), nullptr);
    EXPECT_EQ(cause.error_if()->code, loop_errc::legacy_exception);
    EXPECT_EQ(cause.error_if()->phase, GetParam());
    EXPECT_EQ(cause.error_if()->frame_id, GetParam() == loop_phase::render ? 7U : 0U);
    const auto replay = loop.try_stop_and_join(
        []
        {
            FAIL() << "Already joined";
        });
    ASSERT_NE(replay.error_if(), nullptr);
    EXPECT_EQ(replay.error_if()->phase, GetParam());
    const auto state = loop.statistics();
    EXPECT_TRUE(lifetime.expired());
    EXPECT_EQ(state.accepted, 2U);
    EXPECT_EQ(state.queued, 0U);
    EXPECT_EQ(state.failed, GetParam() == loop_phase::render ? 1U : 0U);
    EXPECT_EQ(state.discarded, GetParam() == loop_phase::render ? 1U : 0U);
    EXPECT_EQ(state.accepted, state.completed + state.failed + state.discarded);
    EXPECT_FALSE(loop.try_submit({9, {}}));
}

INSTANTIATE_TEST_SUITE_P(lifecycle, failure_test,
                         ::testing::Values(loop_phase::render, loop_phase::drain,
                                           loop_phase::shutdown));

/// @brief A null factory result fails on the render thread rather than invoking an empty handler.
TEST(render_failure, rejects_null_handler)
{
    render_loop loop{[]
                     {
                         return std::unique_ptr<frame_handler>{};
                     }};
    EXPECT_THROW(loop.stop_and_join(
                     []
                     {
                         std::this_thread::yield();
                     }),
                 std::runtime_error);
    EXPECT_TRUE(loop.finished());
    const auto result = loop.outcome();
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, loop_errc::missing_handler);
    EXPECT_EQ(result.error_if()->phase, loop_phase::factory);
}

/// @brief Submission identity and thread guards run before queue mutation.
TEST(render_failure, validates_frame_identity_and_main_thread_admission)
{
    cleanup_record record;
    frames::loop loop{[&]
                      {
                          return std::make_unique<failing_handler>(loop_phase::shutdown, record);
                      }};
    EXPECT_THROW(loop.try_submit({0, {}}), std::invalid_argument);
    ASSERT_TRUE(loop.try_submit({1, {}}));
    EXPECT_THROW(loop.try_submit({1, {}}), std::invalid_argument);
    auto foreign = std::async(std::launch::async,
                              [&]
                              {
                                  EXPECT_THROW(loop.try_submit({2, {}}), std::logic_error);
                              });
    foreign.get();
    EXPECT_THROW(loop.stop_and_join(
                     []
                     {
                         std::this_thread::yield();
                     }),
                 std::runtime_error);
    EXPECT_EQ(loop.statistics().accepted, 1U);
    EXPECT_TRUE(record.destroyed);
}

/// @brief Completed frame slots release CPU packets before loop destruction or slot reuse.
TEST(render_failure, completed_snapshots_release_payloads_after_join)
{
    cleanup_record record;
    frames::loop loop{[&]
                      {
                          return std::make_unique<failing_handler>(loop_phase::shutdown, record);
                      }};
    auto data = std::make_shared<payload>();
    const std::weak_ptr<const payload> lifetime{data};
    ASSERT_TRUE(loop.try_submit({1, {}, data}));
    data.reset();
    EXPECT_THROW(loop.stop_and_join(
                     []
                     {
                         std::this_thread::yield();
                     }),
                 std::runtime_error);
    EXPECT_TRUE(lifetime.expired());
}

/// @brief Discarded packet cleanup may query host observations without reentering a held lock.
class observed_payload final
{
  public:
    explicit observed_payload(std::function<void()> released) : released_(std::move(released))
    {
    } ///< Retain test-only cleanup observation.

    ~observed_payload()
    {
        released_();
    } ///< Execute only after queue locks have released.
  private:
    std::function<void()> released_; ///< Borrowed test data outlives joined shutdown.
};

/// @brief Release before the loop destructor even when an assertion exits the test.
class promise_release
{
  public:
    explicit promise_release(std::promise<void>& signal) : signal_(signal)
    {
    } ///< Isolated gate owner.

    ~promise_release()
    {
        open();
    } ///< Guarantee cleanup after failed assertions.

    void open() noexcept
    {
        if (!opened_)
        {
            opened_ = true;
            try
            {
                signal_.set_value();
            }
            catch (...)
            {
                std::terminate();
            }
        }
    } ///< Idempotent release from the test's main thread.
  private:
    std::promise<void>& signal_; ///< Stable future through drain.
    bool opened_ = false;        ///< Main-only state.
};

/// @brief Initialization failure discards accepted CPU packets and releases them before finished().
TEST(render_failure, discards_payloads_outside_queue_lock)
{
    std::promise<void> release;
    std::atomic<bool> released{false};
    const auto gate = release.get_future().share();
    using channel = frame_channel<observed_payload>; ///< Reentrant packet cleanup probe.
    channel::loop loop{[&]() -> std::unique_ptr<channel::handler>
                       {
                           if (gate.wait_for(std::chrono::seconds{5}) != std::future_status::ready)
                           {
                               throw std::runtime_error("factory gate timed out");
                           }

                           throw std::runtime_error("controlled factory failure");
                       }};
    promise_release cleanup{release};
    auto data = std::make_shared<observed_payload>(
        [&]
        {
            EXPECT_EQ(loop.statistics().discarded, 2U);
            released.store(true);
        });
    ASSERT_TRUE(loop.try_submit({1, {}, data}));
    ASSERT_TRUE(loop.try_submit({2, {}, data}));
    data.reset();
    const auto pending = loop.outcome();
    ASSERT_NE(pending.error_if(), nullptr);
    EXPECT_EQ(pending.error_if()->code, loop_errc::not_ready);
    const auto result = loop.try_stop_and_join(
        [&]
        {
            cleanup.open();
        });
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->phase, loop_phase::factory);
    EXPECT_EQ(result.error_if()->code, loop_errc::legacy_exception);
    EXPECT_EQ(result.error_if()->frame_id, 0U);
    EXPECT_TRUE(released.load());
    const auto counts = loop.statistics();
    EXPECT_EQ(counts.accepted, 2U);
    EXPECT_EQ(counts.queued, 0U);
    EXPECT_EQ(counts.completed, 0U);
    EXPECT_EQ(counts.failed, 0U);
    EXPECT_EQ(counts.discarded, 2U);
}
} // namespace atlas::render_host::tests
