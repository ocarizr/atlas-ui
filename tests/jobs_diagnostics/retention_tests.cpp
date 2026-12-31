/** @file @brief Terminal observation under cancellation and bounded capture pressure. */
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>
#include <gtest/gtest.h>

namespace atlas::jobs_diagnostics::tests
{
/// @brief Count deliveries without retaining a copy of the log.
class counting_sink final : public diagnostics::log_output
{
  public:
    bool append(std::string_view text) noexcept override
    {
        ++writes;
        return !text.empty();
    } ///< Accept one nonempty record.

    bool flush() noexcept override
    {
        return true;
    } ///< The sink owns no pending buffer.

    std::atomic<unsigned> writes{0}; ///< Includes terminal cancellation messages.
};

/// @brief An exhausted trace must not suppress completion logging or retain task reservations.
TEST(observer_retention_tests, cancellation_releases_capacity_even_when_capture_overflows)
{
    auto output = std::make_shared<counting_sink>();
    auto log = std::make_shared<diagnostics::logger>(
        diagnostics::logging_options{.level = diagnostics::log_level::debug, .category_levels = {}},
        output);
    auto capture =
        std::make_shared<diagnostics::profiler>(diagnostics::profiling_options{true, 2, 128, 1});
    jobs::job_system_options options;
    options.max_admission_records = 1;
    options.observer = make_observer(log, capture);
    std::atomic<bool> executed{false};
    jobs::job_system pool{options};
    std::stop_source stop;
    stop.request_stop();
    auto cancelled = pool.dispatcher()
                         .with_options({.cancellation = stop.get_token()})
                         .try_run("cancel", &executed,
                                  [](jobs::job_context&, std::atomic<bool>*& entered)
                                  {
                                      *entered = true;
                                  });
    ASSERT_TRUE(pool.try_wait_idle().has_value());
    EXPECT_EQ(cancelled.status(), jobs::job_status::cancelled);
    EXPECT_FALSE(executed.load());
    const auto rejected = pool.dispatcher().try_fence("refused", {}).admission();
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, jobs::job_errc::capacity_exceeded);
    cancelled = {};
    EXPECT_EQ(pool.statistics().admission_records, 0U);
    ASSERT_TRUE(pool.dispatcher().try_fence("retry", {}).wait_result().has_value());
    ASSERT_TRUE(pool.try_wait_idle().has_value());
    const auto full = capture->statistics();
    EXPECT_EQ(full.recorded, diagnostics::instrumentation_enabled ? 2U : 0U);
    EXPECT_EQ(full.dropped, diagnostics::instrumentation_enabled ? 2U : 0U);
    EXPECT_EQ(full.errors, 0U);
    capture->clear();
    EXPECT_EQ(capture->statistics().string_bytes, 0U);
    EXPECT_EQ(capture->statistics().dropped, 0U);
    ASSERT_TRUE(pool.dispatcher().try_fence("reuse", {}).wait_result().has_value());
    ASSERT_TRUE(pool.try_shutdown().has_value());
    EXPECT_EQ(pool.statistics().admission_records, 0U);
    ASSERT_TRUE(log->flush());
    EXPECT_EQ(output->writes.load(), 3U);
    EXPECT_EQ(log->statistics().dropped, 0U);
    EXPECT_EQ(capture->statistics().recorded, diagnostics::instrumentation_enabled ? 2U : 0U);
    EXPECT_EQ(capture->statistics().dropped, 0U);
}
} // namespace atlas::jobs_diagnostics::tests
