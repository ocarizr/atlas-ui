/** @file @brief Invalid snapshots and incomplete live captures cannot fabricate causal evidence. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/causal_trace.hpp>
#include <gtest/gtest.h>
#include <semaphore>
#include <sstream>

namespace atlas::jobs_diagnostics::tests
{
/// @brief Release a blocked callback before runtime teardown on every exit path.
struct gate_release
{
    std::binary_semaphore& gate; ///< Semaphore outlives the runtime and this guard.
    bool armed{true};            ///< Only the coordinator changes the one-shot release state.

    /// @brief Publish one release without exceeding the binary semaphore's maximum.
    void open() noexcept
    {
        if (armed)
        {
            armed = false;
            gate.release();
        }
    }

    /// @brief Unblock accepted work even if snapshot creation or an assertion fails.
    ~gate_release()
    {
        open();
    }
};

/// @brief Independent malformed snapshot conditions with stable readable case identities.
enum class invalid_capture : std::uint8_t
{
    duplicate_task,      ///< Conflicting task identity.
    invalid_label,       ///< Non-UTF-8 task label.
    backward_dependency, ///< Prerequisite finishing after successor readiness.
    self_dependency,     ///< A task depending on itself.
    invalid_status       ///< Nonterminal task presented as a completed record.
};

/// @brief Each variation owns a fresh runtime and snapshot; no shared capture state.
class causal_validation_tests : public testing::TestWithParam<invalid_capture>
{
};

/// @brief Reject tampered ownership/time metadata before writing any caller output.
TEST_P(causal_validation_tests, rejects_invalid_snapshot_before_publishing_json)
{
    jobs::job_system_options options;
    options.trace_capacity = 2;
    jobs::job_system pool{options};
    const auto first = pool.dispatcher().fence("first", {});
    ASSERT_TRUE(pool.dispatcher().fence("second", std::span{&first, 1}).wait_result().has_value());
    auto report = pool.trace_report();
    auto& source = report.tasks.front();
    auto& destination = report.tasks.back();
    switch (GetParam())
    {
        case invalid_capture::duplicate_task:
            destination.id = source.id;
            break;
        case invalid_capture::invalid_label:
            source.name = std::string(1, '\x80');
            break;
        case invalid_capture::backward_dependency:
            source.completed = destination.completed + std::chrono::nanoseconds{1};
            break;
        case invalid_capture::self_dependency:
            source.prerequisites.push_back(source.id);
            break;
        case invalid_capture::invalid_status:
            source.status = jobs::job_status::running;
            break;
    }

    std::ostringstream output;
    const std::array captures{causal_capture{report, 1}};
    constexpr std::array expected{trace_status::invalid_task, trace_status::invalid_label,
                                  trace_status::invalid_dependency,
                                  trace_status::invalid_dependency, trace_status::invalid_task};
    EXPECT_EQ(write_causal_trace(output, captures), expected[static_cast<std::size_t>(GetParam())]);
    EXPECT_TRUE(output.str().empty());
}

/// @brief A rejected process identity must not publish any part of the document.
TEST(causal_validation, invalid_process_preserves_output)
{
    std::ostringstream output;
    output << "sentinel";
    EXPECT_EQ(write_causal_trace(output, {}, 0), trace_status::invalid_process);
    EXPECT_EQ(output.str(), "sentinel");
}

/// @brief A stream refusing the document reports an export failure.
TEST(causal_validation, reports_output_failure)
{
    std::ostringstream output;
    output.setstate(std::ios::badbit);
    EXPECT_EQ(write_causal_trace(output, {}), trace_status::output_failed);
}

/// @brief Refuse streams configured to unwind before publishing a partial document.
TEST(causal_validation, refuses_throwing_streams)
{
    std::ostringstream output;
    output.exceptions(std::ios::badbit);
    EXPECT_EQ(write_causal_trace(output, {}), trace_status::output_failed);
    EXPECT_TRUE(output.str().empty());
}

/// @brief Give malformed capture variations readable CTest and failure identities.
std::string invalid_capture_name(const testing::TestParamInfo<invalid_capture>& info)
{
    constexpr std::array names{"duplicate_task", "invalid_utf8", "backward_dependency",
                               "self_dependency", "nonterminal_status"};
    return std::string{names[static_cast<std::size_t>(info.param)]};
}

INSTANTIATE_TEST_SUITE_P(malformed, causal_validation_tests,
                         testing::ValuesIn(std::array{
                             invalid_capture::duplicate_task, invalid_capture::invalid_label,
                             invalid_capture::backward_dependency, invalid_capture::self_dependency,
                             invalid_capture::invalid_status}),
                         invalid_capture_name);

/// @brief A live callback has pending metadata and no invented terminal execution interval.
TEST(causal_trace_tests, pending_capture_and_missing_edges_are_explicit)
{
    jobs::job_system_options options;
    options.trace_capacity = 1;
    std::binary_semaphore release{0};
    jobs::job_system pool{options};
    gate_release release_on_exit{release};
    const auto held =
        pool.dispatcher().run("held", &release,
                              [](jobs::job_context&, auto*& gate) noexcept
                              {
                                  if (!gate->try_acquire_for(std::chrono::seconds{5}))
                                  {
                                      return jobs::job_result::failure(
                                          jobs::job_failure{jobs::job_errc::callback_failed});
                                  }

                                  return jobs::job_result::success();
                              });
    const auto pending = pool.trace_report();
    release_on_exit.open();
    ASSERT_TRUE(held.wait_result().has_value());
    const std::array captures{causal_capture{pending, 1}};
    std::ostringstream live;
    EXPECT_EQ(write_causal_trace(live, captures), trace_status::success);
    EXPECT_NE(live.str().find("\"pending\":1"), std::string::npos);
    EXPECT_NE(live.str().find("\"traceEvents\":[]"), std::string::npos);
    auto partial = pool.trace_report();
    ASSERT_EQ(partial.tasks.size(), 1U);
    partial.tasks.front().prerequisites.push_back(99);
    std::ostringstream incomplete;
    const std::array missing{causal_capture{partial, 1}};
    EXPECT_EQ(write_causal_trace(incomplete, missing), trace_status::success);
    EXPECT_NE(incomplete.str().find("\"missing_edges\":1"), std::string::npos);
    EXPECT_EQ(incomplete.str().find("\"ph\":\"s\""), std::string::npos);
}
} // namespace atlas::jobs_diagnostics::tests
