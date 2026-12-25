/** @file @brief Owner-phase menu navigation and Flow document tests. */
#include "prepared_support.hpp"
#include <atlas/ui_content/flow.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Read a stable typed graph and produce a deterministic traversal.
TEST(menu_flow, ParsesAndTraversesDeclarativeGraph)
{
    constexpr auto xml = R"(<flow version="1">
      <region id="main" initial="home"/>
      <screen id="home" region="main" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"/>
      <screen id="settings" region="main" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/>
      <transition id="open-settings" from="home" to="settings" operation="push"/>
      <transition id="close-settings" from="settings" operation="back"/>
    </flow>)";
    const auto parsed = parse_flow_xml({xml});
    if (!parsed)
    {
        FAIL() << "Invalid Flow";
        return;
    }

    const auto& graph = *parsed;
    EXPECT_EQ(plan_flow_path(graph, "home", "settings"),
              (std::vector<std::string>{"open-settings"}));
    const auto reopened = parse_flow_xml({write_flow_xml(graph)});
    if (!reopened)
    {
        FAIL() << "Flow did not round trip";
        return;
    }

    EXPECT_EQ(write_flow_xml(*reopened), write_flow_xml(graph));
    const auto id = [](std::uint64_t number, assets::asset_type type)
    {
        return assets::asset_ref{
            {assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), number}, type};
    };
    const prepared_flow cooked{
        {id(3, assets::asset_type::flow), 1},
        graph,
        {{id(1, assets::asset_type::ui), {{id(1, assets::asset_type::ui), 1}}},
         {id(2, assets::asset_type::ui), {{id(2, assets::asset_type::ui), 1}}}}};
    const auto bytes = encoded_bytes(cooked);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 1U);
    const auto decoded = try_decode_prepared_flow(bytes);
    if (!decoded)
    {
        FAIL() << "Missing decoded";
        return;
    }

    EXPECT_EQ(write_flow_xml(decoded->graph), write_flow_xml(graph));
    auto broken = graph;
    broken.transitions.front().to = "missing";
    EXPECT_FALSE(validate_flow(broken));
    broken = graph;
    broken.transitions.erase(broken.transitions.begin());
    EXPECT_FALSE(validate_flow(broken));
    broken = graph;
    broken.regions.front().owner = "settings";
    EXPECT_FALSE(validate_flow(broken));
    broken = graph;
    broken.parameters.push_back({"allowed", false});
    broken.transitions.front().guard = flow_guard{"allowed", true};
    EXPECT_FALSE(plan_flow_path(broken, "home", "settings"));
    broken.transitions.front().guard = flow_guard{"allowed", std::int64_t{1}};
    EXPECT_FALSE(validate_flow(broken));
}

/// @brief Reject malformed shape, invalid declarations and unknown transition types explicitly.
TEST(menu_flow, RejectsIncompleteGraphsAndMalformedFields)
{
    EXPECT_FALSE(parse_flow_xml({"<flow"}));
    EXPECT_FALSE(parse_flow_xml({"<flow version='1'><unknown/></flow>"}));
    EXPECT_FALSE(
        parse_flow_xml({"<flow version='1'><region id='main' initial='missing'/></flow>"}));
    EXPECT_FALSE(parse_flow_xml(
        {"<flow version='1'><transition id='bad' from='missing' operation='unknown'/></flow>"}));
    EXPECT_TRUE(write_flow_xml({}).empty());
    EXPECT_FALSE(plan_flow_path({}, "unknown", "unknown"));
}
} // namespace atlas::ui_content::tests
