/** @file @brief Collection authoring and prepared construction use identical typed records. */
#include <array>
#include <atlas/mvvm_content/document.hpp>
#include <atlas/mvvm_content/prepared.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::mvvm_content::tests
{
/// @brief Canonical XML and prepared decoding preserve full unsigned keys and typed values.
TEST(mvvm_collection_content, XmlAndPreparedPreserveTypedRecords)
{
    constexpr auto xml = R"(<ViewModel version="1" name="inventory">
      <Collections><Collection name="items">
        <Fields><Field name="label" type="text" value="empty" /></Fields>
        <Items><Item key="18446744073709551615"><Value type="text" value="book" /></Item></Items>
      </Collection></Collections></ViewModel>)";
    const auto definition_result = try_parse_xml(xml);
    ASSERT_NE(definition_result.value_if(), nullptr);
    const auto& definition = *definition_result.value_if();
    const auto written_result = try_write_xml(definition);
    ASSERT_NE(written_result.value_if(), nullptr);
    const auto& written = *written_result.value_if();
    const auto parsed_result = try_parse_xml(written);
    ASSERT_NE(parsed_result.value_if(), nullptr);
    const auto& parsed = *parsed_result.value_if();
    const auto canonical_result = try_write_xml(parsed);
    ASSERT_NE(canonical_result.value_if(), nullptr);
    const auto& canonical = *canonical_result.value_if();
    EXPECT_EQ(canonical, written);
    const auto encoded_result = try_encode_prepared(definition);
    ASSERT_NE(encoded_result.value_if(), nullptr);
    const auto& encoded = *encoded_result.value_if();
    const auto schema_result = try_decode_prepared(encoded);
    ASSERT_NE(schema_result.value_if(), nullptr);
    const auto& schema = *schema_result.value_if();
    mvvm::view_model model{schema};
    const auto slot = schema.collection("items");
    const auto view = model.capture(slot);
    ASSERT_EQ(view.size(), 1);
    EXPECT_EQ(view.item(0).key, std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(view.text(view.item(0), schema.item_field(slot, "label")), "book");
}

/// @brief Malformed collection metadata is rejected before schema publication.
class invalid_collection_xml : public ::testing::TestWithParam<const char*>
{
};

/// @brief Collection subgroups, unsigned keys and typed records have strict grammar.
TEST_P(invalid_collection_xml, RejectsInvalidCollection)
{
    const std::string xml = "<ViewModel version='1' name='model'><Collections>" +
                            std::string{GetParam()} + "</Collections></ViewModel>";
    const auto parsed = try_parse_xml(xml);
    ASSERT_NE(parsed.error_if(), nullptr);
    const auto code = parsed.error_if()->code;
    EXPECT_TRUE(code == content_errc::vocabulary || code == content_errc::schema);
    EXPECT_EQ(parsed.value_if(), nullptr);
}

/// @brief Stable authored cases cover ambiguity, type and identity errors.
constexpr std::array invalid_collections{
    "<Collection name='items'><Fields/><Fields/></Collection>",
    "<Collection name='items'><Items><Item key='0'/></Items></Collection>",
    "<Collection name='items'><Items><Item key='-1'/></Items></Collection>",
    "<Collection name='items'><Items><Item key='18446744073709551616'/></Items></Collection>",
    "<Collection name='items'><Items><Item key='1'/><Item key='1'/></Items></Collection>",
    "<Collection name='items'><Unknown/></Collection>",
    "<Collection name='items'><Items><Item key='1'><Value type='number' "
    "value='nan'/></Item></Items></Collection>",
    "<Collection name='items'><Fields><Field name='x' type='integer' "
    "value='0'/></Fields><Items><Item key='1'><Value type='boolean' "
    "value='true'/></Item></Items></Collection>",
    "<Collection name='items'><Items><Item key='1' extra='x'/></Items></Collection>"};
INSTANTIATE_TEST_SUITE_P(collections, invalid_collection_xml,
                         ::testing::ValuesIn(invalid_collections));

/// @brief The v1 scalar envelope remains readable alongside collection v2 records.
TEST(mvvm_collection_content, ScalarPreparedVersionRemainsCompatible)
{
    const auto bytes_result = try_encode_prepared({"scalar", {{"count", std::int64_t{7}}}});
    ASSERT_NE(bytes_result.value_if(), nullptr);
    const auto& bytes = *bytes_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 1U);
    const auto schema_result = try_decode_prepared(bytes);
    ASSERT_NE(schema_result.value_if(), nullptr);
    const auto& schema = *schema_result.value_if();
    mvvm::view_model model{schema};
    EXPECT_EQ(model.integer(schema.field("count")), 7);
    const auto collections_result = try_parse_xml(
        R"(<ViewModel version="1" name="model"><Collections><Collection name="items"/></Collections></ViewModel>)");
    ASSERT_NE(collections_result.value_if(), nullptr);
    const auto& collections = *collections_result.value_if();
    const auto encoded_result = try_encode_prepared(collections);
    ASSERT_NE(encoded_result.value_if(), nullptr);
    const auto& encoded = *encoded_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(encoded.at(4)), 2U);
    const auto decoded_result = try_decode_prepared(encoded);
    ASSERT_NE(decoded_result.value_if(), nullptr);
    const auto& decoded = *decoded_result.value_if();
    EXPECT_EQ(decoded.describe().collections.size(), 1);
}
} // namespace atlas::mvvm_content::tests
