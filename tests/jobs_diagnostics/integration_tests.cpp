/**
 * @file
 * @brief Behavioral coverage for integration with isolated scenario ownership and cleanup.
 */

#include "../diagnostics/recorded_text.hpp"
#include <atlas/diagnostics/instrumentation.hpp>
#include <atlas/diagnostics/logging.hpp>
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>
#include <gtest/gtest.h>

#include <sstream>

namespace atlas::jobs_diagnostics::tests
{
/// @brief Composition without a configured destination needs no terminal observer.
TEST(observer_tests, empty_destinations_disable_observation)
{
    EXPECT_FALSE(make_observer({}, {}));
}

/// @brief Immutable logging filters that reject every emitted outcome need no terminal delivery.
TEST(integration_tests, omits_observer_when_all_outcome_severities_are_filtered)
{
    diagnostics::logging_options options;
    options.level = diagnostics::log_level::off;
    EXPECT_FALSE(make_observer(std::make_shared<diagnostics::logger>(options), {}));
    options.level = diagnostics::log_level::error;
    EXPECT_TRUE(make_observer(std::make_shared<diagnostics::logger>(options), {}));
}

/// @brief A runtime-disabled immutable capture must not install a terminal observer.
TEST(integration_tests, omits_runtime_disabled_profile_only_observer)
{
    diagnostics::profiling_options options;
    options.enabled = false;
    const auto capture = std::make_shared<diagnostics::profiler>(options);
    EXPECT_FALSE(make_observer({}, capture));
    EXPECT_EQ(capture->statistics().recorded, 0U);
    EXPECT_EQ(capture->statistics().errors, 0U);
}

/// @brief A profile-only integration must not install an idle observer when capture is compiled
/// out.
TEST(integration_tests, omits_profile_only_observer_when_probes_are_disabled)
{
    const auto result = make_observer({}, std::make_shared<diagnostics::profiler>());
    EXPECT_EQ(static_cast<bool>(result), diagnostics::instrumentation_enabled);
}

/// @brief Verify failed and skipped jobs emit logs and chrome events without changing results.
TEST(integration_tests,
     failed_and_skipped_jobs_emit_logs_and_chrome_events_without_changing_results)
{
    /// @brief Scenario state for output, isolated per test and released through RAII.
    class output final : public diagnostics::log_output
    {
      public:
        /// @brief Record or deliberately fail output as selected by this isolated logging scenario.
        bool append(std::string_view text) noexcept override
        {
            return content.append(text);
        }

        /// @brief Acknowledge or deliberately fail the scenario's controlled output flush.
        bool flush() noexcept override
        {
            return true;
        }

        /// @brief Scenario-owned content used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        test_support::recorded_text content;
    };

    auto target = std::make_shared<output>();
    auto log = std::make_shared<diagnostics::logger>(diagnostics::logging_options{}, target);
    auto profile = std::make_shared<diagnostics::profiler>();
    jobs::job_system_options options;
    options.observer = make_observer(log, profile);
    jobs::job_system pool{options};
    auto dispatcher = pool.dispatcher();
    auto failed = dispatcher.run("broken",
                                 [](jobs::job_context&) noexcept
                                 {
                                     return jobs::job_result::failure(
                                         jobs::job_failure{jobs::job_errc::callback_failed, 42});
                                 });
    auto skipped = dispatcher.after(failed, "dependent",
                                    [](jobs::job_context&)
                                    {
                                        FAIL();
                                    });
    const auto typed = dispatcher.run("refused",
                                      [](jobs::job_context&) noexcept
                                      {
                                          return jobs::job_result::failure(jobs::job_failure{
                                              jobs::job_errc::callback_failed, 71});
                                      });
    pool.shutdown();
    const auto failure = failed.outcome();
    ASSERT_NE(failure.error_if(), nullptr);
    EXPECT_EQ(failure.error_if()->detail, 42U);
    EXPECT_EQ(skipped.status(), jobs::job_status::skipped);
    EXPECT_TRUE(log->flush());
    EXPECT_NE(target->content.view().find("broken"), std::string::npos);
    EXPECT_NE(target->content.view().find("failed"), std::string::npos);
    EXPECT_NE(target->content.view().find("refused failed"), std::string::npos);
    EXPECT_NE(target->content.view().find("origin=" + std::to_string(typed.id()) + " detail=71"),
              std::string::npos);
    EXPECT_EQ(profile->statistics().recorded, diagnostics::instrumentation_enabled ? 6U : 0U);
    std::ostringstream trace;
    EXPECT_TRUE(profile->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("\"result\":\"failed\"") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("\"result\":\"skipped\"") != std::string::npos,
              diagnostics::instrumentation_enabled);
}
} // namespace atlas::jobs_diagnostics::tests
