/** @file @brief Generation descriptors preserve source contracts through canonical UI XML. */
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <atlas/ui_content/document.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <utility>

namespace atlas::ui_content::tests
{
namespace
{
/// @brief Serialized scenarios remain ordinary XML data beside this behavioral context.
std::string generation_fixture(const char* name)
{
    std::ifstream input{std::string{ATLAS_GENERATION_DATA} + "/" + name, std::ios::binary};
    if (!input)
    {
        ADD_FAILURE() << "missing generation fixture";
        return {};
    }

    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}
} // namespace

/// @brief Source templates, collection routes and typed absent values survive canonical saving.
TEST(generation_authoring, HostAndWidgetRoundTrip)
{
    for (const auto name : {"generation_host.xml", "generation_widget.xml"})
    {
        const auto parsed = parsed_document({generation_fixture(name), name});
        const auto canonical = write_xml(parsed);
        EXPECT_EQ(write_xml(parsed_document({canonical})), canonical);
    }
}

/// @brief Binary widget records must retain item contracts and bindings without XML interpretation.
TEST(generation_authoring, PreparedWidgetPreservesItemDescriptors)
{
    const assets::asset_ref widget{
        assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"),
        assets::asset_type::widget};
    prepared_view source;
    source.source = widget;
    source.view = parsed_document({generation_fixture("generation_widget.xml")});
    source.dependencies.push_back({widget, 1});
    const auto bytes = encoded_bytes(source);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 13U);
    const auto restored = decoded_view(bytes);
    EXPECT_EQ(write_xml(restored.view), write_xml(source.view));
    EXPECT_EQ(encoded_bytes(restored), bytes);
}

/// @brief Exact extent authoring opts into new wire versions without changing legacy bytes.
TEST(generation_authoring, VirtualExtentsRoundTripThroughXmlAndPrepared)
{
    const auto parsed = parsed_document({generation_fixture("generation_virtual.xml")});
    const auto canonical = write_xml(parsed);
    EXPECT_NE(canonical.find("version=\"4\""), std::string::npos);
    EXPECT_EQ(write_xml(parsed_document({canonical})), canonical);
    prepared_view source;
    source.source = {assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000003"),
                     assets::asset_type::menu};
    source.view = parsed;
    const auto widget = parsed.entry_templates[0].source;
    const auto model = parsed.models[0].source;
    source.widgets.push_back(
        {widget, parsed_document({generation_fixture("generation_widget.xml")})});
    source.models.push_back(
        {model, mvvm::compile({"inventory", {}, {}, {}, {{"records", {{"width", 20.0}}, {}}}})});
    source.dependencies = {{model, 1}, {widget, 1}, {source.source, 1}};
    std::ranges::sort(source.dependencies, {}, &prepared_dependency::source);
    const auto bytes = encoded_bytes(source);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 14U);
    const auto restored = decoded_view(bytes);
    EXPECT_EQ(write_xml(restored.view), canonical);
    EXPECT_EQ(encoded_bytes(restored), bytes);
}

namespace
{
/// @brief One independent invalid native descriptor is also rejected by canonical XML saving.
struct invalid_generation_case
{
    const char* name;          ///< Readable contract failure.
    bool widget;               ///< Select the widget contract or generated host source.
    void (*mutate)(document&); ///< Make exactly one descriptor invariant invalid.
};

/// @brief Typed descriptor mutations exercise validation shared by every input path.
std::vector<invalid_generation_case> invalid_generation_cases()
{
    return {
        {"DynamicExplicit", false,
         [](document& source)
         {
             source.elements[0].generation->policy = {generation_capacity::dynamic, 0,
                                                      empty_cell_policy::explicit_cells};
         }},
        {"DynamicFixedCount", false,
         [](document& source)
         {
             source.elements[0].generation->policy = {generation_capacity::dynamic, 1,
                                                      empty_cell_policy::available};
         }},
        {"AuthoredChildren", false,
         [](document& source)
         {
             element child;
             child.id = "child";
             child.parent = "items";
             source.elements.push_back(std::move(child));
         }},
        {"WrongPanel", false,
         [](document& source)
         {
             source.elements[0].panel = ui::leaf_layout{};
         }},
        {"UnknownModel", false,
         [](document& source)
         {
             source.elements[0].generation->model = "missing";
         }},
        {"DuplicateAlias", false,
         [](document& source)
         {
             source.entry_templates.push_back(source.entry_templates.front());
         }},
        {"WrongAssetType", false,
         [](document& source)
         {
             source.entry_templates[0].source.type = assets::asset_type::ui;
         }},
        {"UnknownItemContext", true,
         [](document& source)
         {
             source.elements[0].item_properties[0].context = "missing";
         }},
        {"WrongAbsentType", true,
         [](document& source)
         {
             source.elements[0].item_properties[0].absent = false;
         }},
        {"DuplicateItemField", true,
         [](document& source)
         {
             source.item_context->fields.push_back(source.item_context->fields[0]);
         }},
        {"DuplicateTargetProperty", true,
         [](document& source)
         {
             source.elements[0].item_properties.push_back(source.elements[0].item_properties[0]);
         }},
        {"PresenceTwoWay", true,
         [](document& source)
         {
             source.elements[1].item_properties[0].binding.mode = ui_mvvm::binding_mode::two_way;
         }},
    };
}

/// @brief Each case receives a fresh parsed source and one isolated mutation.
class generation_validation_test : public testing::TestWithParam<invalid_generation_case>
{
};
} // namespace

/// @brief Saving cannot bypass the same invariant checks used by parsed and prepared construction.
TEST_P(generation_validation_test, RejectsInvalidDescriptor)
{
    const auto test = GetParam();
    auto source = parsed_document(
        {generation_fixture(test.widget ? "generation_widget.xml" : "generation_host.xml")});
    test.mutate(source);
    EXPECT_TRUE(write_xml(source).empty());
}

INSTANTIATE_TEST_SUITE_P(Contracts, generation_validation_test,
                         testing::ValuesIn(invalid_generation_cases()),
                         [](const testing::TestParamInfo<invalid_generation_case>& info)
                         {
                             return info.param.name;
                         });
} // namespace atlas::ui_content::tests
