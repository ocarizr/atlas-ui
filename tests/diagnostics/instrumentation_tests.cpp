/** @file @brief Build-controlled optional library instrumentation contracts. */
#include <atlas/diagnostics/services.hpp>
#include <gtest/gtest.h>
#include <sstream>
#include <system_error>

namespace atlas::diagnostics::tests
{
/// @brief Isolated synchronous output that can simulate a failing application destination.
class instrumentation_output final : public log_output
{
  public:
    bool fail = false; ///< Injected output failure, configured before observation.
    std::string text;  ///< Recorded operation labels for this case only.

    /// @brief Append synchronously or simulate a failing diagnostic destination.
    bool append(std::string_view value) noexcept override
    {
        if (fail)
        {
            return false;
        }

        text.append(value);
        return true;
    }

    bool flush() noexcept override
    {
        return true;
    } ///< No external storage requires flushing.
};

/// @brief Logging stays independent of the build-time profiling policy and contains output errors.
class instrumentation_logging_test : public ::testing::TestWithParam<bool>
{
};

/// @brief Checked operations preserve the original error even if diagnostic output itself fails.
TEST_P(instrumentation_logging_test, preserves_error_with_optional_capture_disabled)
{
    auto output = std::make_shared<instrumentation_output>();
    output->fail = GetParam();
    logging_options options;
    options.asynchronous = false;
    auto log = std::make_shared<logger>(options, output);
    services destinations{log, {}};
    const auto run = [&]
    {
        operation_measurement scope{destinations, {"operation.failed", "test.cpu"}};
        scope.fail();
        return std::errc::invalid_argument;
    };
    EXPECT_EQ(run(), std::errc::invalid_argument);
    if (GetParam())
    {
        EXPECT_GT(destinations.log->statistics().errors, 0U);
    }
    else
    {
        EXPECT_NE(output->text.find("operation.failed"), std::string::npos);
    }
}

INSTANTIATE_TEST_SUITE_P(outputs, instrumentation_logging_test, ::testing::Bool());

/// @brief Explicit failure records one error even when marked twice and without unwinding.
TEST(instrumentation_tests, records_explicit_failure_once)
{
    auto output = std::make_shared<instrumentation_output>();
    logging_options options;
    options.asynchronous = false;
    const auto log = std::make_shared<logger>(options, output);
    services destinations{log, {}};
    {
        operation_measurement measured{destinations, {"checked.operation", "test.cpu"}};
        measured.fail();
        measured.fail();
    }
    const auto position = output->text.find("checked.operation");
    ASSERT_NE(position, std::string::npos);
    EXPECT_EQ(output->text.find("checked.operation", position + 1), std::string::npos);
    EXPECT_EQ(log->statistics().errors, 0U);
}

/// @brief A checked failure reaches the trace only when profiling is compiled in.
TEST(instrumentation_tests, records_explicit_failure_in_enabled_trace)
{
    services destinations{{}, std::make_shared<profiler>()};
    {
        operation_measurement measured{destinations, {"checked.operation", "test.cpu"}};
        measured.fail();
    }
    std::ostringstream trace;
    ASSERT_TRUE(destinations.profile->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("failed") != std::string::npos, instrumentation_enabled);
    EXPECT_EQ(destinations.profile->statistics().recorded, instrumentation_enabled ? 1U : 0U);
}

/// @brief Enabled probes retain labeled CPU intervals; disabled probes produce no events.
TEST(instrumentation_tests, respects_build_policy_and_explicit_destination)
{
    services destinations{{}, std::make_shared<profiler>()};
    {
        operation_measurement scope{destinations, {"test.operation", "test.cpu"}};
    }
    EXPECT_EQ(destinations.profile->statistics().recorded, instrumentation_enabled ? 1U : 0U);
    services absent;
    operation_measurement inactive{absent, {"absent", "test.cpu"}};
    EXPECT_FALSE(inactive.observed());
}

/// @brief An early return records the failure without changing the original status.
TEST(instrumentation_tests, contains_failures_and_marks_early_return)
{
    services destinations{{}, std::make_shared<profiler>()};
    const auto run = [&]
    {
        operation_measurement scope{destinations, {"failed.operation", "test.cpu"}};
        scope.fail();
        return std::errc::io_error;
    };
    EXPECT_EQ(run(), std::errc::io_error);
    std::ostringstream trace;
    ASSERT_TRUE(destinations.profile->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("failed.operation") != std::string::npos, instrumentation_enabled);
    if (instrumentation_enabled)
    {
        EXPECT_NE(trace.str().find("failed"), std::string::npos);
    }
}
} // namespace atlas::diagnostics::tests
