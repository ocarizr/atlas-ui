/** @file @brief Pure checks preserve authored data and locate invalid input. */
#include "support.hpp"
#include <algorithm>
#include <atlas/localization/validation.hpp>

namespace atlas::localization::tests
{
/// @brief Only the fallback table needs index storage, regardless of declaration order.
TEST(catalog_validation, reports_exact_scratch_and_preserves_source)
{
    auto data = fixture();
    std::reverse(data.languages.begin(), data.languages.end());
    data.fallback = "EN";
    std::array<validation_slot, 4> scratch{};
    const auto small = validate_catalog(data, std::span{scratch}.first(3));
    ASSERT_NE(small.error_if(), nullptr);
    EXPECT_EQ(small.error_if()->code, catalog_errc::insufficient_space);
    EXPECT_EQ(small.error_if()->required_slots, 4U);
    EXPECT_TRUE(validate_catalog(data, scratch).has_value());
    EXPECT_EQ(data.fallback, "EN");
    EXPECT_EQ(data.languages.back().tag, "en");
    EXPECT_EQ(data.languages.back().messages.front().key, "title");
    data.languages.front().tag = "En";
    const auto duplicate = validate_catalog(data, scratch);
    ASSERT_NE(duplicate.error_if(), nullptr);
    EXPECT_EQ(duplicate.error_if()->code, catalog_errc::duplicate_language);
    EXPECT_EQ(duplicate.error_if()->language_index, 3U);
}

/// @brief Distinguish an empty schema from a missing fallback.
TEST(catalog_validation, accepts_empty_tables_without_scratch)
{
    definition data{"en", {language{}}};
    data.languages.front().tag = "en";
    EXPECT_TRUE(validate_catalog(data, {}).has_value());
    data.languages.clear();
    const auto empty = validate_catalog(data, {});
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(empty.error_if()->code, catalog_errc::language_count);
}

/// @brief Propagate a precise byte offset through form, message and table checks.
TEST(catalog_validation, identifies_invalid_continuation)
{
    auto data = fixture();
    data.languages[0].messages[3].forms[5] = "ok\xe2\x82!";
    std::array<validation_slot, 4> scratch{};
    const auto checked = validate_catalog(data, scratch);
    ASSERT_NE(checked.error_if(), nullptr);
    const auto& error = *checked.error_if();
    EXPECT_EQ(error.code, catalog_errc::invalid_continuation);
    EXPECT_EQ(error.operation, catalog_operation::form);
    EXPECT_EQ(error.language_index, 0U);
    EXPECT_EQ(error.message_index, 3U);
    EXPECT_EQ(error.form_index, 5U);
    EXPECT_EQ(error.byte_offset, 4U);
}

/// @brief All fallback positions including 65,535 must survive indexing.
TEST(catalog_validation, covers_full_index_width_and_rejects_larger_tables_before_sizing)
{
    definition data{"en", {language{}, language{}}};
    auto& schema = data.languages.back();
    schema.tag = "en";
    data.languages.front().tag = "fr";
    for (unsigned i = 0; i < 65536; ++i)
    {
        schema.messages.push_back(message{std::to_string(i), ""});
    }

    data.languages.front().messages.push_back(schema.messages.back());
    std::vector<validation_slot> slots(65536);
    EXPECT_TRUE(validate_catalog(data, slots).has_value());
    schema.messages.emplace_back();
    const auto rejected = validate_catalog(data, {});
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, catalog_errc::message_count);
    EXPECT_EQ(rejected.error_if()->language_index, 1U);
    EXPECT_EQ(rejected.error_if()->required_slots, 0U);
}

/// @brief Exactly 512 fields of 16 KiB including their keys consume the decoded budget.
TEST(catalog_validation, includes_keys_in_the_decoded_limit)
{
    definition data{"en", {language{}}};
    auto& schema = data.languages.front();
    schema.tag = "en";
    for (unsigned i = 0; i < 512; ++i)
    {
        const auto key = std::to_string(i);
        schema.messages.push_back(message{key, std::string(16384 - key.size(), 'x')});
    }

    std::array<validation_slot, 512> scratch{};
    EXPECT_TRUE(validate_catalog(data, scratch).has_value());
    schema.messages.back().text = std::string(16385 - schema.messages.back().key.size(), 'x');
    const auto rejected = validate_catalog(data, scratch);
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(rejected.error_if()->code, catalog_errc::decoded_limit);
    EXPECT_EQ(rejected.error_if()->message_index, 511U);
}

/// @brief Reuse the same slots after rejection without carrying duplicate marks forward.
TEST(catalog_validation, reports_authored_positions_in_each_table)
{
    auto data = fixture();
    std::array<validation_slot, 5> scratch{};
    auto& schema = data.languages[0].messages;
    schema.push_back(schema.front());
    const auto repeated = validate_catalog(data, scratch);
    ASSERT_NE(repeated.error_if(), nullptr);
    EXPECT_EQ(repeated.error_if()->code, catalog_errc::duplicate_key);
    EXPECT_EQ(repeated.error_if()->message_index, 4U);
    schema.pop_back();

    auto& translations = data.languages[2].messages;
    translations.push_back(translations.front());
    const auto translated = validate_catalog(data, scratch);
    ASSERT_NE(translated.error_if(), nullptr);
    EXPECT_EQ(translated.error_if()->code, catalog_errc::duplicate_key);
    EXPECT_EQ(translated.error_if()->language_index, 2U);
    EXPECT_EQ(translated.error_if()->message_index, 1U);

    translations.back().key = "absent";
    const auto unknown = validate_catalog(data, scratch);
    ASSERT_NE(unknown.error_if(), nullptr);
    EXPECT_EQ(unknown.error_if()->code, catalog_errc::unknown_key);
    EXPECT_EQ(unknown.error_if()->language_index, 2U);
    EXPECT_EQ(unknown.error_if()->message_index, 1U);
    translations.back().key = "title";
    EXPECT_TRUE(validate_catalog(data, scratch).has_value());
}

/// @brief Table markers must distinguish the last legal language from an unused slot.
TEST(catalog_validation, covers_language_limit_and_direction)
{
    definition data{"en-0", {}};
    for (unsigned i = 0; i < 128; ++i)
    {
        auto& table = data.languages.emplace_back();
        table.tag = "en-" + std::to_string(i);
        table.messages.push_back(message{"key", ""});
    }

    validation_slot scratch[1]{};
    EXPECT_TRUE(validate_catalog(data, scratch).has_value());
    data.languages.back().direction = static_cast<text_direction>(2);
    const auto direction = validate_catalog(data, scratch);
    ASSERT_NE(direction.error_if(), nullptr);
    EXPECT_EQ(direction.error_if()->code, catalog_errc::invalid_direction);
    EXPECT_EQ(direction.error_if()->language_index, 127U);
    data.languages.emplace_back();
    const auto count = validate_catalog(data, scratch);
    ASSERT_NE(count.error_if(), nullptr);
    EXPECT_EQ(count.error_if()->code, catalog_errc::language_count);
}

/// @brief Field boundaries include the first byte beyond the admitted range.
TEST(catalog_validation, validates_tag_and_text_bounds)
{
    definition data{"abcdefgh-abcdefg-abcdefg-abcdefg-abcdefg-abcdefg-abcdefg-abcdef",
                    {language{}}};
    auto& schema = data.languages.front();
    schema.tag = data.fallback;
    ASSERT_EQ(schema.tag.size(), 63U);
    schema.messages.push_back(message{std::string(128, 'k'), std::string(16384, 'a')});
    validation_slot scratch[1]{};
    EXPECT_TRUE(validate_catalog(data, scratch).has_value());
    schema.tag.push_back('a');
    const auto tag = validate_catalog(data, scratch);
    ASSERT_NE(tag.error_if(), nullptr);
    EXPECT_EQ(tag.error_if()->code, catalog_errc::tag_length);
    EXPECT_EQ(tag.error_if()->byte_offset, 63U);
    schema.tag.pop_back();
    schema.messages.front().key.push_back('a');
    const auto key = validate_catalog(data, scratch);
    ASSERT_NE(key.error_if(), nullptr);
    EXPECT_EQ(key.error_if()->code, catalog_errc::text_limit);
    EXPECT_EQ(key.error_if()->byte_offset, 128U);
}
} // namespace atlas::localization::tests
