/** @file @brief Invalid table and XML inputs cannot become a published localization catalog. */
#include "support.hpp"
#include <limits>

namespace atlas::localization::tests
{
/// @brief Failed normalization identifies the offending byte without publishing a partial tag.
TEST(localization_tags, rejects_invalid_tag_before_normalizing)
{
    const auto tag = normalize_tag("pt_Br");
    ASSERT_NE(tag.error_if(), nullptr);
    EXPECT_EQ(tag.error_if()->code, catalog_errc::invalid_subtag);
    EXPECT_EQ(tag.error_if()->byte_offset, 2U);
}

/// @brief Never hand a partial table to an editor that supplied malformed XML.
TEST(localization_xml, rejects_bad_syntax_with_position)
{
    const auto parsed = parse_xml("<localization>");
    ASSERT_NE(parsed.error_if(), nullptr);
    EXPECT_EQ(parsed.error_if()->code, catalog_errc::xml_syntax);
    EXPECT_NE(parsed.error_if()->byte_offset, catalog_error::absent);
}

/// @brief Named table mutations share one validation fixture rather than duplicating setup.
class invalid_catalog : public ::testing::TestWithParam<unsigned>
{
};

/// @brief Validate programmatically prepared data through the same contract as XML input.
TEST_P(invalid_catalog, rejects_invalid_definition)
{
    auto data = fixture();
    switch (GetParam())
    {
        case 0:
            data.fallback = "de";
            break;
        case 1:
            data.languages.push_back(data.languages[0]);
            break;
        case 2:
            data.languages[0].messages.push_back(data.languages[0].messages[0]);
            break;
        case 3:
            data.languages[1].messages[0].key = "unknown";
            break;
        case 4:
            data.languages[0].messages.back().forms[5].reset();
            break;
        case 5:
            data.languages[0].messages[0].text = "\xff";
            break;
        case 6:
            data.languages[0].messages[0].forms[5] = "ambiguous";
            break;
        case 7:
            data.languages[0].messages[0].key.clear();
            break;
        case 8:
            data.languages[0].tag = "bad_underscore";
            break;
        case 9:
            data.languages[0].messages[0].text = std::string(16385, 'a');
            break;
        default:
            data.languages.clear();
            break;
    }

    constexpr std::array codes{catalog_errc::missing_fallback, catalog_errc::duplicate_language,
                               catalog_errc::duplicate_key,    catalog_errc::unknown_key,
                               catalog_errc::invalid_message,  catalog_errc::invalid_utf8,
                               catalog_errc::invalid_message,  catalog_errc::empty_key,
                               catalog_errc::invalid_subtag,   catalog_errc::text_limit,
                               catalog_errc::language_count};
    rejected(context::create(std::move(data), fake_rule), codes[GetParam()]);
}

INSTANTIATE_TEST_SUITE_P(invariants, invalid_catalog, ::testing::Range(0U, 11U));

/// @brief Strict schema parsing rejects unexpected structure, malformed data and unknown forms.
class invalid_xml : public ::testing::TestWithParam<const char*>
{
};

/// @brief Invalid XML never produces a usable table.
TEST_P(invalid_xml, rejects_malformed_authored_content)
{
    rejected(parse_xml(GetParam()), catalog_errc::xml_structure);
}

INSTANTIATE_TEST_SUITE_P(
    schema, invalid_xml,
    ::testing::Values("<wrong/>", "<localization fallback='en'><language tag='en'/></localization>",
                      "<!DOCTYPE x><localization/>", "<localization fallback='en' unknown='x'/>",
                      "<localization fallback='en'><language tag='en' direction='ltr'><plural "
                      "key='x'><form category='bad'>x</form></plural></language></localization>",
                      "<localization fallback='en'><language tag='en' direction='ltr'><string "
                      "key='x'><child/></string></language></localization>"));

/// @brief Counts and adapter results are validated even when no native backend is injected.
TEST_F(context_fixture, rejects_invalid_counts_and_adapter_results)
{
    rejected(
        source->resolve(accepted(source->key("items")), std::numeric_limits<double>::infinity()),
        catalog_errc::nonfinite_count);
    const auto invalid = [](auto, auto) noexcept
    {
        // The injected adapter deliberately supplies an out-of-range wire value.
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
        return plural_result::success(static_cast<plural_category>(255));
    };
    auto bad = accepted(context::create(fixture(), invalid));
    ASSERT_NE(bad, nullptr);
    rejected(bad->resolve(accepted(bad->key("items")), 1), catalog_errc::invalid_selector);
}

/// @brief Duplicate XML attributes cannot silently select one authored language contract.
TEST(localization_xml, rejects_duplicate_attributes)
{
    rejected(
        parse_xml(
            R"(<localization fallback="en" fallback="pt"><language tag="en" direction="ltr"/></localization>)"),
        catalog_errc::xml_structure);
}

/// @brief UTF-8 validation rejects overlong, surrogate, truncated and embedded-NUL strings.
TEST(localization_unicode, rejects_invalid_scalars)
{
    for (const std::string& bad :
         {std::string{"\xc0\x80"}, std::string{"\xed\xa0\x80"}, std::string{"\xf4\x90\x80\x80"},
          std::string{"\xc2"}, std::string{"a\0b", 3}})
    {
        auto data = fixture();
        data.languages[0].messages[0].text = bad;
        EXPECT_FALSE(context::create(std::move(data), fake_rule).has_value());
    }
}

/// @brief Serialization preserves authored text and refuses invalid XML scalars.
TEST(localization_xml, serializes_checked_table_or_refuses_output)
{
    auto data = fixture();
    const auto xml = accepted(write_xml(data));
    const auto round_trip = accepted(parse_xml(xml));
    ASSERT_EQ(round_trip.languages.size(), data.languages.size());
    EXPECT_EQ(round_trip.languages.front().messages.front().text, "Settings");
    data.languages.front().messages.front().text = "bad\x01";
    rejected(write_xml(data), catalog_errc::xml_character);
}

/// @brief Checked registration rejects null function pointers before acquiring a slot.
TEST_F(context_fixture, rejects_null_callbacks)
{
    rejected(source->observe(static_cast<bool (*)(std::uint64_t) noexcept>(nullptr)),
             catalog_errc::invalid_observer);
    rejected(context::create(fixture(), static_cast<decltype(&select_plural)>(nullptr)),
             catalog_errc::invalid_selector);
}

/// @brief A missing backend must never silently apply a rule from another locale.
TEST(localization_backend, preserves_native_failure)
{
    if (!plural_backend_available())
    {
        rejected(select_plural("en", 1), catalog_errc::plural_unavailable);
        return;
    }

    rejected(select_plural("en", std::numeric_limits<double>::infinity()),
             catalog_errc::nonfinite_count);
    rejected(select_plural("bad_tag", 1), catalog_errc::invalid_subtag);
}
} // namespace atlas::localization::tests
