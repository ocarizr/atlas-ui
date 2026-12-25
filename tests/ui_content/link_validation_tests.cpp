/** @file @brief Link failures retain the authored identity and field across transports. */
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <algorithm>
#include <atlas/ui_content/link_validation.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::ui_content::tests
{
namespace
{
/// @brief Sibling declaration order does not constrain dependency order.
document linked_view()
{
    return parsed_document({R"(<ui version="1">
       <element id="root" panel="canvas"/>
       <element id="a" parent="root"><horizontal-boundary source="b"/></element>
       <element id="b" parent="root"/>
    </ui>)"});
}

/// @brief No references to the validated candidate escape on failure.
void expect_failure(const link_result& result, std::string_view id, link_errc code,
                    std::string_view field)
{
    const auto* error = result.error_if();
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->code, code);
    EXPECT_EQ(error->id, id);
    EXPECT_EQ(error->field, field);
}

/// @brief Native documents, canonical XML and prepared records agree on a mixed-axis cycle.
TEST(document_links, RejectsCycleBeforeBuildingAnyRuntimeHandles)
{
    auto native = linked_view();
    const auto xml = write_xml(native);
    const assets::asset_ref asset{
        assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"),
        assets::asset_type::ui};
    const prepared_view prepared{asset, native, {{asset, 1}}, {}, {}};
    const auto bytes = encoded_bytes(prepared);
    for (auto candidate : {native, parsed_document({xml}), decoded_view(bytes).view})
    {
        EXPECT_TRUE(check_document_links(candidate).has_value());
        candidate.elements[2].vertical = sibling_boundary{"a"};
        const auto failure = check_document_links(candidate);
        candidate.elements.clear();
        expect_failure(failure, "b", link_errc::cycle, "vertical-boundary");
    }

    EXPECT_EQ(write_xml(native), xml);
    EXPECT_EQ(encoded_bytes(prepared), bytes);
}

/// @brief A shared predecessor can supply both axes and many dependent siblings.
TEST(document_links, SharedSourceIsNotACycle)
{
    auto candidate = linked_view();
    candidate.elements[1].vertical = sibling_boundary{"b"};
    auto copy = candidate.elements[1];
    copy.id = "c";
    candidate.elements.push_back(copy);
    EXPECT_TRUE(check_document_links(candidate).has_value());
    candidate.elements[1].vertical = sibling_boundary{"missing"};
    expect_failure(check_document_links(candidate), "a", link_errc::unknown, "vertical-boundary");
    candidate.elements[1].vertical.reset();
    candidate.elements.back().parent = "missing";
    expect_failure(check_document_links(candidate), "c", link_errc::unknown, "parent");
}

/// @brief Reject an invalid action binding before evaluating the model or invoking any route.
TEST(document_links, InvalidActionHasAnOwnerAndField)
{
    auto candidate = linked_view();
    candidate.models.emplace_back().name = "hud";
    auto& action = candidate.elements[1].actions.emplace_back();
    action.model = "hud";
    action.binding.action = "go";
    action.binding.arguments.emplace_back(std::numeric_limits<double>::infinity());
    expect_failure(check_document_links(candidate), "a", link_errc::invalid, "action.arguments");
    action.binding.arguments.clear();
    action.model = "missing";
    expect_failure(check_document_links(candidate), "a", link_errc::unknown, "action.model");
}

/// @brief Build a connected graph with a guard, without mounting or loading any screen.
flow_document graph()
{
    flow_document value;
    value.regions.push_back({"main", "home", {}});
    value.screens = {{"home", "main", {}}, {"other", "main", {}}};
    value.parameters.push_back({"allowed", true});
    value.transitions.push_back(
        {"open", "home", "other", flow_operation::push, flow_guard{"allowed", true}});
    return value;
}

/// @brief A child may be declared before an owner whose own link is broken.
TEST(flow_links, AttributesMissingOwnerToTheDeclaringRegion)
{
    auto candidate = graph();
    candidate.regions[0].owner = "parent";
    candidate.regions.push_back({"outer", "parent", "missing"});
    candidate.screens.push_back({"parent", "outer", {}});
    const auto result = check_flow_links(candidate);
    expect_failure(result, "outer", link_errc::unknown, "owner");
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->index, 1U);
}

/// @brief Each mutation names the field and owner that must be reported.
struct invalid_link
{
    void (*edit)(flow_document&); ///< Mutate a fresh candidate.
    link_errc code;               ///< Expected first rejection.
    const char* id;               ///< Declaration owner.
    const char* field;            ///< Exact failed link.
};

/// @brief Exercise each failure independently of XML parser diagnostics.
class flow_link_test : public ::testing::TestWithParam<invalid_link>
{
};

/// @brief Validation does not need a mounted catalog or executable controls.
TEST_P(flow_link_test, ReportsTheRejectedDeclaration)
{
    auto candidate = graph();
    ASSERT_TRUE(check_flow_links(candidate).has_value());
    const auto& test = GetParam();
    test.edit(candidate);
    expect_failure(check_flow_links(candidate), test.id, test.code, test.field);
}

/// @brief Include a syntactically sound graph whose other screen is unreachable.
constexpr invalid_link cases[]{{[](flow_document& value)
                                {
                                    value.regions.front().owner = "other";
                                },
                                link_errc::cycle, "main", "owner"},
                               {[](flow_document& value)
                                {
                                    value.screens[1].region = "lost";
                                },
                                link_errc::unknown, "other", "region"},
                               {[](flow_document& value)
                                {
                                    value.transitions[0].to = "lost";
                                },
                                link_errc::unknown, "open", "to"},
                               {[](flow_document& value)
                                {
                                    value.transitions[0].guard->equals = std::int64_t{1};
                                },
                                link_errc::invalid, "open", "guard.equals"},
                               {[](flow_document& value)
                                {
                                    value.transitions.clear();
                                },
                                link_errc::unreachable, "other", "region"},
                               {[](flow_document& value)
                                {
                                    value.transitions[0].action = 8;
                                },
                                link_errc::invalid, "open", "action"},
                               {[](flow_document& value)
                                {
                                    value.screens[1].id = "home";
                                },
                                link_errc::duplicate, "home", "screen.id"}};
INSTANTIATE_TEST_SUITE_P(graph_errors, flow_link_test, ::testing::ValuesIn(cases),
                         [](const ::testing::TestParamInfo<invalid_link>& test)
                         {
                             std::string name{test.param.field};
                             std::ranges::replace(name, '.', '_');
                             return test.param.code == link_errc::unreachable ? "unreachable"
                                                                              : name;
                         });
} // namespace
} // namespace atlas::ui_content::tests
