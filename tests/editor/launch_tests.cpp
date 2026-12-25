/** @file @brief Editor launch validation precedes all document and graphics I/O. */
#include "editor_launch.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief All value-taking options must leave the next flag unconsumed.
class editor_option_test : public testing::TestWithParam<const char*>
{
};

/// @brief Even a help invocation must diagnose a missing path or asset.
TEST_P(editor_option_test, RejectsMissingValues)
{
    const auto* option = GetParam();
    const char* arguments[] = {"--help", option, "--warp"};
    auto result = parse_options(arguments);
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_NE(result.error_if()->find(option), std::string::npos);
    EXPECT_FALSE(parse_options(std::span{arguments}.first(2)).has_value());
    arguments[2] = "";
    EXPECT_FALSE(parse_options(arguments).has_value());
}

INSTANTIATE_TEST_SUITE_P(launch, editor_option_test,
                         testing::Values("--document", "--project", "--asset-root", "--flow",
                                         "--flow-actions"));

/// @brief Invalid Flow action identities surface a command-line diagnostic.
TEST(editor_launch, RejectsMalformedFlowActions)
{
    const char* args[] = {"--flow-actions", "bad-id"};
    const auto result = parse_options(args);
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_NE(result.error_if()->find("--flow-actions"), std::string::npos);
}

/// @brief Document order and shell overrides survive the parser boundary.
TEST(editor_launch, KeepsExplicitTargetsAndRejectsConflictingRoots)
{
    const char* args[] = {"--document",        "first.xml",  "--graphics-smoke-test",
                          "--workspace-shell", "--document", "second.xml",
                          "--recover",         "--warp"};
    const auto result = parse_options(args);
    const auto* options = result.value_if();
    ASSERT_NE(options, nullptr);
    EXPECT_TRUE(options->smoke && options->workspace_shell && options->recover && options->warp);
    EXPECT_EQ(options->files, (std::vector<std::filesystem::path>{"first.xml", "second.xml"}));
    const char* conflicting[] = {"--project", "descriptor", "--asset-root", "assets"};
    EXPECT_FALSE(parse_options(conflicting).has_value());
    const char* duplicate[] = {"--project", "one", "--project", "two"};
    EXPECT_FALSE(parse_options(duplicate).has_value());
}
} // namespace atlas::editor::tests
