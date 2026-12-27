/** @file @brief Authored XML round trips and strict rejection of ambiguous definitions. */
#include <array>
#include <atlas/mvvm_content/document.hpp>
#include <gtest/gtest.h>

namespace atlas::mvvm_content::tests
{
/// @brief Field creation is data-driven and the canonical writer preserves exact scalar values.
TEST(mvvm_xml, RoundTripsEditableDefinitionsWithoutNativeClasses)
{
    const auto source_result = try_parse_xml(R"(<ViewModel version="1" name="hud"><Fields>
        <Field name="xp" type="integer" value="-9223372036854775808"/>
        <Field name="title" type="text" value="a&amp;b&#10;c"/>
        </Fields><Actions><Action name="gain"><Param name="amount" type="integer"/></Action></Actions>
        <Events><Event name="done"/></Events></ViewModel>)");
    ASSERT_NE(source_result.value_if(), nullptr);
    const auto& source = *source_result.value_if();
    const auto canonical_result = try_write_xml(source);
    ASSERT_NE(canonical_result.value_if(), nullptr);
    const auto& canonical = *canonical_result.value_if();
    const auto restored_result = try_parse_xml(canonical);
    ASSERT_NE(restored_result.value_if(), nullptr);
    const auto& restored = *restored_result.value_if();
    EXPECT_EQ(restored.name, "hud");
    ASSERT_EQ(restored.fields.size(), 2);
    EXPECT_EQ(restored.fields[0].initial, source.fields[0].initial);
    EXPECT_EQ(restored.fields[1].initial, source.fields[1].initial);
    const auto rewritten_result = try_write_xml(restored);
    ASSERT_NE(rewritten_result.value_if(), nullptr);
    const auto& rewritten = *rewritten_result.value_if();
    EXPECT_EQ(rewritten, canonical);
}

/// @brief Authoring errors fail before a schema/model is published.
class invalid_xml : public ::testing::TestWithParam<const char*>
{
};

/// @brief Unsupported or ambiguous authoring input is rejected explicitly.
TEST_P(invalid_xml, RejectsInvalidDocument)
{
    const auto parsed = try_parse_xml(GetParam());
    ASSERT_NE(parsed.error_if(), nullptr);
    const auto code = parsed.error_if()->code;
    EXPECT_TRUE(code == content_errc::vocabulary || code == content_errc::schema);
    EXPECT_EQ(parsed.value_if(), nullptr);
}

/// @brief Stable readable case names keep XML and malformed bytes out of test identifiers.
std::string invalid_xml_name(const ::testing::TestParamInfo<const char*>& info)
{
    static constexpr std::array names{"UnsupportedVersion", "UnknownAttribute", "NonfiniteNumber",
                                      "DuplicateField",     "Doctype",          "DuplicateGroup"};
    return names.at(info.index);
}

INSTANTIATE_TEST_SUITE_P(
    documents, invalid_xml,
    ::testing::Values("<ViewModel version='2' name='hud'/>",
                      "<ViewModel version='1' name='hud' extra='x'/>",
                      "<ViewModel version='1' name='hud'><Fields><Field name='x' type='number' "
                      "value='nan'/></Fields></ViewModel>",
                      "<ViewModel version='1' name='hud'><Fields><Field name='x' type='integer' "
                      "value='1'/><Field name='x' type='integer' value='2'/></Fields></ViewModel>",
                      "<!DOCTYPE ViewModel><ViewModel version='1' name='hud'/>",
                      "<ViewModel version='1' name='hud'><Fields/><Fields/></ViewModel>"),
    invalid_xml_name);
} // namespace atlas::mvvm_content::tests
