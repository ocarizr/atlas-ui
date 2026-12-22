/** @file @brief Bounded failure reporting independently of structured logging. */
#include <atlas/diagnostics/emergency.hpp>
#include <gtest/gtest.h>

namespace atlas::diagnostics::tests
{
/// @brief Exercise both rejected delivery and recursion without using the ordinary logger.
class recursive_output final : public emergency_output
{
  public:
    /// @brief Borrow the test log.
    explicit recursive_output(emergency_log& target) : log{target}
    {
    }

    /// @brief Try to report while draining, then decline the original delivery.
    bool write(memory_failure failure) noexcept override
    {
        ++calls;
        nested = log.report(failure);
        return false;
    }

    emergency_log& log; ///< Instance being drained.
    int calls{};        ///< Outer calls only.
    bool nested{};      ///< Nested admission status.
};

/// @brief Reject overflow without replacing the original cause, even across shutdown.
TEST(emergency_tests, preserves_first_record_and_accounts_for_full_and_closed_admission)
{
    memory_failure records[1]{};
    emergency_log log{records};
    EXPECT_TRUE(log.report({42, 512, 64}));
    EXPECT_FALSE(log.report({13, 128, 8}));
    log.shutdown();
    EXPECT_FALSE(log.report({21, 16, 8}));
    EXPECT_EQ(records[0].code, 42U);
    EXPECT_EQ(records[0].requested_bytes, 512U);
    EXPECT_EQ(records[0].alignment, 64U);
    EXPECT_EQ(log.statistics().dropped, 2U);
    recursive_output output{log};
    EXPECT_FALSE(log.drain(output));
    EXPECT_EQ(output.calls, 1);
    EXPECT_TRUE(log.drain(output));
    EXPECT_EQ(output.calls, 1);
}

/// @brief Output errors retire the record once and cannot recursively fill the next batch.
TEST(emergency_tests, counts_reentrant_and_rejected_output_separately)
{
    memory_failure records[2]{};
    emergency_log log{records};
    recursive_output output{log};
    ASSERT_TRUE(log.report({42, 512, 64}));
    EXPECT_FALSE(log.drain(output));
    EXPECT_FALSE(output.nested);
    EXPECT_EQ(output.calls, 1);
    EXPECT_EQ(log.statistics().dropped, 1U);
    EXPECT_EQ(log.statistics().sink_failures, 1U);
    EXPECT_TRUE(log.report({13, 128, 8}));
}

/// @brief No fallback logger, allocation or output callback is needed when disabled.
TEST(emergency_tests, counts_disabled_reporting)
{
    emergency_log disabled{};
    recursive_output output{disabled};
    EXPECT_FALSE(disabled.report({42, 512, 64}));
    EXPECT_TRUE(disabled.drain(output));
    EXPECT_EQ(output.calls, 0);
    EXPECT_EQ(disabled.statistics().dropped, 1U);
}
} // namespace atlas::diagnostics::tests
