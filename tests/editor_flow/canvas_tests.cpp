/** @file @brief Real Atlas pointer routing for the reusable graph surface. */
#include "fixture.hpp"
#include <atlas/editor_flow/canvas.hpp>

namespace atlas::editor_flow::tests
{
/// @brief Input/tree snapshots retain the injected allocator until the complete surface retires.
TEST(flow_canvas, RetainsAndReleasesHostMemoryResource)
{
    session owner{example()};
    workspace tool{owner};
    auto memory = std::make_shared<std::pmr::synchronized_pool_resource>();
    const std::weak_ptr<std::pmr::memory_resource> borrowed = memory;
    {
        canvas view{tool, {}, memory};
        memory.reset();
        EXPECT_FALSE(borrowed.expired());
    }
    EXPECT_TRUE(borrowed.expired());
}

/// @brief Capture survives a repaint between motion and release without duplicating revisions.
TEST(flow_canvas, CapturedDragCommitsOneRevisionThroughAtlasInput)
{
    session owner{example()};
    workspace tool{owner};
    jobs::job_system jobs{1};
    ui::layout_engine layout{jobs.dispatcher()};
    ui::paint_engine paint{jobs.dispatcher()};
    canvas view{tool};
    ASSERT_FALSE(view.arrange({0, 0, 600, 400}, layout, paint).quads().empty());
    const auto revision = owner.revision();
    const std::array events{ui::input_event{ui::input_kind::pointer_down, {30, 35}},
                            ui::input_event{ui::input_kind::pointer_move, {80, 75}}};
    EXPECT_TRUE(view.process(events));
    EXPECT_EQ(owner.revision(), revision);
    (void)view.arrange({0, 0, 600, 400}, layout, paint);
    EXPECT_TRUE(view.process(std::array{ui::input_event{ui::input_kind::pointer_up, {80, 75}}}));
    EXPECT_DOUBLE_EQ(owner.current().layout.front().x, 60);
    EXPECT_DOUBLE_EQ(owner.current().layout.front().y, 60);
    EXPECT_TRUE(owner.undo());
    EXPECT_EQ(owner.revision(), revision);
}

/// @brief Cancel and out-of-viewport input leave every persisted node unchanged.
TEST(flow_canvas, CancelAndOutsidePressDoNotMoveNodes)
{
    session owner{example()};
    workspace tool{owner};
    jobs::job_system jobs{1};
    ui::layout_engine layout{jobs.dispatcher()};
    ui::paint_engine paint{jobs.dispatcher()};
    canvas view{tool};
    (void)view.arrange({0, 0, 600, 400}, layout, paint);
    const std::array events{ui::input_event{ui::input_kind::pointer_down, {30, 35}},
                            ui::input_event{ui::input_kind::pointer_move, {80, 75}},
                            ui::input_event{ui::input_kind::pointer_cancel}};
    (void)view.process(events);
    EXPECT_FALSE(owner.dirty());
    EXPECT_DOUBLE_EQ(tool.position({item_kind::screen, "home"}).x, 10);
    (void)view.process(std::array{ui::input_event{ui::input_kind::pointer_down, {700, 500}}});
    EXPECT_FALSE(owner.dirty());
}

/// @brief Each eligible release creates a separate route without moving the source.
TEST(flow_canvas, ConnectorDropsCreateIndependentRoutesWithoutMovingNodes)
{
    session owner{example()};
    workspace tool{owner};
    tool.add_screen({"settings", "viewport", owner.current().graph.screens.front().asset},
                    {300, 20}, "Settings");
    tool.add_region({"tabs", "", "home", "tab_host"});
    tool.add_screen({"tab", "tabs", {{}, assets::asset_type::submenu}}, {300, 120}, "Tab");
    jobs::job_system jobs{1};
    ui::layout_engine layout{jobs.dispatcher()};
    ui::paint_engine paint{jobs.dispatcher()};
    canvas view{tool};
    const auto revision = owner.revision();
    const std::array start{ui::input_event{ui::input_kind::pointer_down, {154, 42}},
                           ui::input_event{ui::input_kind::pointer_move, {330, 42}}};

    (void)view.arrange({0, 0, 600, 400}, layout, paint);
    (void)view.process(start);
    (void)view.process(std::array{ui::input_event{ui::input_kind::pointer_cancel}});
    (void)view.process(start);
    (void)view.process(std::array{ui::input_event{ui::input_kind::pointer_up, {550, 180}}});
    (void)view.process(start);
    (void)view.process(std::array{ui::input_event{ui::input_kind::pointer_up, {330, 142}}});
    EXPECT_EQ(owner.revision(), revision);

    for (int i = 0; i < 2; ++i)
    {
        (void)view.arrange({0, 0, 600, 400}, layout, paint);
        (void)view.process(start);
        EXPECT_TRUE(
            view.process(std::array{ui::input_event{ui::input_kind::pointer_up, {330, 42}}}));
    }

    const auto routes = tool.routes("home");
    ASSERT_EQ(routes.size(), 2U);
    EXPECT_EQ(routes.front().to, "settings");
    EXPECT_NE(routes.front().id, routes.back().id);
    EXPECT_EQ(tool.position({item_kind::screen, "home"}), (point{10, 20}));
}

/// @brief Reconnect and rename retain route identity, guards and selection.
TEST(flow_canvas, RouteCaptionsAndHitTargetsStayDistinctAfterReconnect)
{
    session owner{example()};
    workspace tool{owner};
    const auto asset = owner.current().graph.screens.front().asset;
    tool.add_screen({"settings", "viewport", asset}, {340, 20}, "Settings");
    tool.add_screen({"help", "viewport", asset}, {340, 150}, "Help");
    tool.connect({"checked", "home", "settings", ui_content::flow_operation::push,
                  ui_content::flow_guard{"ready", true}});
    tool.connect({"alternate", "home", "settings", ui_content::flow_operation::replace});
    tool.connect({"back", "settings", "", ui_content::flow_operation::back});
    tool.rename({item_kind::transition, "alternate"}, "Open without history");

    auto moved = tool.routes("home").front();
    moved.to = "help";
    tool.update_transition(moved);
    tool.rename({item_kind::screen, "help"}, "Help Center");
    EXPECT_EQ(tool.caption({item_kind::transition, "checked"}), "Help Center");
    EXPECT_EQ(tool.caption({item_kind::transition, "alternate"}), "Open without history");
    const auto routes = tool.routes("home");
    ASSERT_EQ(routes.size(), 2U);
    EXPECT_EQ(routes.front().id, "checked");
    EXPECT_EQ(routes.front().guard.value_or(ui_content::flow_guard{}).parameter, "ready");

    jobs::job_system jobs{1};
    ui::layout_engine layout{jobs.dispatcher()};
    ui::paint_engine paint{jobs.dispatcher()};
    canvas view{tool};
    (void)view.arrange({0, 0, 650, 400}, layout, paint);
    const auto labels = view.labels();
    const auto target =
        std::ranges::find(labels, item_ref{item_kind::transition, "checked"}, &canvas_label::item);
    ASSERT_NE(target, labels.end());
    EXPECT_EQ(target->text, "* Help Center");
    const auto at = ui::layout_point{target->bounds.x + target->bounds.width / 2,
                                     target->bounds.y + target->bounds.height / 2};
    (void)view.process(std::array{ui::input_event{ui::input_kind::pointer_down, at},
                                  ui::input_event{ui::input_kind::pointer_up, at}});
    ASSERT_EQ(tool.selection().size(), 1U);
    EXPECT_EQ(tool.selection().front(), (item_ref{item_kind::transition, "checked"}));
}
} // namespace atlas::editor_flow::tests
