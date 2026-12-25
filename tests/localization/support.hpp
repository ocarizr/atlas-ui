/** @file @brief Shared reproducible localization fixtures and deterministic injected rules. */
#pragma once
#include <atlas/localization/context.hpp>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>

namespace atlas::localization::tests
{
/// @brief Record failed setup or unexpected rejection before returning an inert value.
template <class T> T accepted(catalog_result<T> result)
{
    if (auto* value = result.value_if())
    {
        return std::move(*value);
    }

    ADD_FAILURE() << "Unexpected localization failure "
                  << static_cast<int>(result.error_if()->code);
    return {};
}

/// @brief Check a specific rejection while keeping the owning result alive.
template <class T> void rejected(const catalog_result<T>& result, catalog_errc code)
{
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->code, code);
}

/// @brief Read an isolated immutable repository fixture; production never opens this file.
inline definition fixture()
{
    std::ifstream file{std::string{ATLAS_LOCALIZATION_DATA_DIR} + "/strings.xml", std::ios::binary};
    if (!file)
    {
        ADD_FAILURE() << "missing localization test fixture";
        return {};
    }

    return accepted(parse_xml(
        std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}}));
}

/// @brief Explicit fake is not a claim that English rules implement every language.
inline plural_result fake_rule(std::string_view, double count) noexcept
{
    return plural_result::success(count == 1 ? plural_category::one : plural_category::other);
}

/// @brief Each test owns a fresh catalog, revision and observer list.
class context_fixture : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        source = accepted(context::create(fixture(), fake_rule));
        ASSERT_NE(source, nullptr);
    } ///< Require a complete initial publication.

    std::unique_ptr<context> source; ///< Per-test single owner context.
};
} // namespace atlas::localization::tests
