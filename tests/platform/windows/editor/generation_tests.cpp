/** @file @brief Generation controls compose through the native editor's accessible owner routes. */
#include "../../../ui_content/generation_content_fixture.hpp"
#include "editor_view.hpp"
#include <algorithm>

namespace atlas::editor::tests
{
/// @brief Every editor owns its source, streamer, input channel and preview.
using generation_native_test = ui_content::tests::generation_content_fixture;

/// @brief Other inspector launchers cannot overlap a generated settings page.
TEST_F(generation_native_test, DedicatedGenerationPageOwnsItsInspectorControls)
{
    const auto parsed_session = ui_content::parse_xml({read("generation_host.xml")});
    if (!parsed_session)
    {
        FAIL() << "Expected parsed session";
    }

    document_session session{*parsed_session, {*storage}};
    editor_view view{session, jobs, "unused.xml", {}};
    const auto channel = std::make_shared<accessibility::channel>();
    view.bind_accessibility(channel);
    const window::window_state state{1280, 900, 1};
    (void)view.snapshot(state, {});
    const auto snapshot = channel->read();
    const auto launch = std::ranges::find_if(snapshot->nodes(),
                                             [](const auto& node)
                                             {
                                                 return node.name == "Item generation...";
                                             });
    ASSERT_NE(launch, snapshot->nodes().end());
    ASSERT_TRUE(channel->request({launch->id, accessibility::action::invoke}));
    (void)view.snapshot(state, {});
    EXPECT_TRUE(std::ranges::none_of(channel->read()->nodes(),
                                     [](const auto& node)
                                     {
                                         return node.name == "Theme...";
                                     }));
    EXPECT_TRUE(std::ranges::any_of(channel->read()->nodes(),
                                    [](const auto& node)
                                    {
                                        return node.name == "Mode: generated";
                                    }));
}
} // namespace atlas::editor::tests
