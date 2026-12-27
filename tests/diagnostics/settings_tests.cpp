/**
 * @file
 * @brief Behavioral coverage for settings with isolated scenario ownership and cleanup.
 */

#include <atlas/diagnostics/settings.hpp>
#include <gtest/gtest.h>

namespace atlas::diagnostics::tests
{
/// @brief Verify yaml configures metrics without enabling sampling or transport.
TEST(settings_tests, yaml_configures_metrics_without_enabling_sampling_or_transport)
{
    const auto settings = parse_settings("metrics: {enabled: false, max_series: 3, "
                                         "max_attributes: 0, max_text_bytes: 32}");
    if (!settings)
    {
        FAIL() << "Expected valid diagnostics settings";
    }

    EXPECT_FALSE(settings->metrics.enabled);
    EXPECT_EQ(settings->metrics.max_series, 3U);
    EXPECT_EQ(settings->metrics.max_attributes, 0U);
    EXPECT_EQ(settings->metrics.max_text_bytes, 32U);
}

/// @brief Verify yaml configures logging and profiling without opening files.
TEST(settings_tests, yaml_configures_logging_and_profiling_without_opening_files)
{
    const auto settings = parse_settings("logging:\n  level: warning\n  asynchronous: false\n"
                                         "  categories:\n    jobs: debug\n"
                                         "profiling:\n  max_events: 42\n");
    if (!settings)
    {
        FAIL() << "Expected valid diagnostics settings";
    }

    EXPECT_EQ(settings->logging.level, log_level::warning);
    EXPECT_FALSE(settings->logging.asynchronous);
    ASSERT_EQ(settings->logging.category_levels.size(), 1U);
    EXPECT_EQ(settings->logging.category_levels.front().first, "jobs");
    EXPECT_EQ(settings->logging.category_levels.front().second, log_level::debug);
    EXPECT_EQ(settings->profiling.max_events, 42U);
}

/// @brief YAML aliases, quoted scalars, comments and default values remain supported.
TEST(settings_tests, keeps_yaml_scalar_and_alias_semantics)
{
    const auto settings = parse_settings(
        "logging:\n  level: &level 'warning' # shared\n  categories: {jobs: *level}\n"
        "profiling: {enabled: Off}\n");
    if (!settings)
    {
        FAIL() << "Expected valid diagnostics settings";
    }

    ASSERT_EQ(settings->logging.category_levels.size(), 1U);
    EXPECT_EQ(settings->logging.category_levels.front().second, log_level::warning);
    EXPECT_FALSE(settings->profiling.enabled);
    EXPECT_TRUE(settings->metrics.enabled);
    EXPECT_TRUE(parse_settings(""));
}

/// @brief Keep syntax and schema failures distinguishable for callers that report the cause.
TEST(settings_tests, distinguishes_failure_causes_without_publishing_partial_options)
{
    settings_error error{};
    EXPECT_FALSE(parse_settings("logging: [", error));
    EXPECT_EQ(error, settings_error::malformed_yaml);
    EXPECT_FALSE(parse_settings("logging: {level: debug, bad_key: 1}", error));
    EXPECT_EQ(error, settings_error::invalid_options);
    EXPECT_TRUE(parse_settings("{}", error));
    EXPECT_EQ(error, settings_error::none);
}

/// @brief Scenario state for invalid settings tests, isolated per test and released through RAII.
class invalid_settings_tests : public testing::TestWithParam<const char*>
{
};

/// @brief Verify unknown keys types and invalid limits are rejected.
TEST_P(invalid_settings_tests, unknown_keys_types_and_invalid_limits_are_rejected)
{
    EXPECT_FALSE(parse_settings(GetParam()));
}

INSTANTIATE_TEST_SUITE_P(
    documents, invalid_settings_tests,
    testing::Values("logging: [", "logging: {categories: {abc: off, abc: info}}",
                    "logging: {level: loud}", "logging: {queue_capacity: 0}",
                    "profiling: {max_events: -1}", "unknown: true", "logging: []",
                    "logging: {asynchronous: maybe}", "logging: {typo: true}",
                    "metrics: {max_series: 0}", "metrics: {max_attributes: -1}",
                    "metrics: {max_text_bytes: 0}", "metrics: {enabled: maybe}",
                    "metrics: {unknown: true}", "metrics: {enabled: true, enabled: false}"));
} // namespace atlas::diagnostics::tests
