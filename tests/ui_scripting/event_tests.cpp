/** @file @brief UI lifecycle and routed input share the same serial behavior technology. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_scripting/event_handler.hpp>
#include <bit>
#include <gtest/gtest.h>

namespace atlas::ui_scripting::tests
{
/// @brief An empty behavior and an invalid event cannot enter the interpreter.
TEST(ui_script_events, RejectsMissingBehaviorAndInvalidVocabulary)
{
    ui::command_buffer commands;
    ui::routed_event event{};
    event_handler empty{std::shared_ptr<scripting::session>{}};
    EXPECT_TRUE(empty.on_event(event, commands).rejected);
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    auto behavior = std::make_shared<scripting::session>(model);
    event_handler handler{behavior};
    event.kind = std::bit_cast<ui::event_kind>(std::uint8_t{255});
    EXPECT_TRUE(handler.on_event(event, commands).rejected);
    EXPECT_EQ(behavior->inspect().calls, 0U);
}

/// @brief The owner-thread Lua bridge exposes signed wheel axes after the existing event arguments.
TEST(ui_script_events, DispatchesWheelMetadataWithoutChangingExistingArguments)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    auto behavior = std::make_shared<scripting::session>(model);
    behavior->load(
        "return {pointer_scroll=function(dt,phase,x,y,key,action,action_phase,alive,sx,sy,...) "
        "assert(select('#',...)==0 and sx==0.5 and sy==-1 and alive); return true end}");
    model->begin_frame(1);
    behavior->begin_frame(1);
    event_handler handler{behavior};
    ui::command_buffer commands;
    ui::routed_event event{};
    event.kind = ui::event_kind::pointer_scroll;
    event.target_alive = true;
    event.scroll = {0.5f, -1};
    EXPECT_TRUE(handler.on_event(event, commands).stop);
}

/// @brief Malformed UI responses must reject the script's commands before model admission.
TEST(ui_script_events, InvalidResponseRollsBackScriptDemands)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    auto behavior = std::make_shared<scripting::session>(model);
    behavior->load("local c=model.field('count'); return {pointer_down=function() model.set(c,3); "
                   "return 7 end}");
    model->begin_frame(1);
    behavior->begin_frame(1);
    event_handler handler{behavior};
    ui::command_buffer commands;
    ui::routed_event event{};
    event.kind = ui::event_kind::pointer_down;
    const auto response = handler.on_event(event, commands);
    EXPECT_TRUE(response.rejected);
    EXPECT_TRUE(response.stop);
    EXPECT_FALSE(response.capture_pointer);
    EXPECT_TRUE(behavior->inspect().failed);
    EXPECT_EQ(model->inspect().commands, 0);
}

/// @brief A rejected lifecycle callback closes admission for the rest of the input frame.
TEST(ui_script_events, RejectedStartStopsFrameBeforeEnable)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    auto behavior = std::make_shared<scripting::session>(model);
    ASSERT_TRUE(behavior->try_load("return {start=function() return 17 end}").has_value());
    model->begin_frame(1);
    behavior->begin_frame(1);
    jobs::job_system workers{1};
    ui::layout_engine layout{workers.dispatcher()};
    ui::element_tree tree;
    ui::input_session input{tree};
    input.bind(tree.create(), std::make_shared<event_handler>(behavior));
    const auto source = tree.snapshot();
    input.begin_frame(1, source, layout.calculate(source));
    EXPECT_TRUE(input.statistics().failed);
    EXPECT_EQ(input.statistics().callbacks, 1U);
    EXPECT_TRUE(behavior->inspect().failed);
    EXPECT_EQ(model->inspect().commands, 0U);
}

/// @brief Boolean response flags preserve UI focus/capture/propagation policies.
TEST(ui_script_events, ReturnsTypedInputResponses)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    auto behavior = std::make_shared<scripting::session>(model);
    behavior->load("return {pointer_down=function() return false,true,false,true,false end}");
    model->begin_frame(1);
    behavior->begin_frame(1);
    event_handler handler{behavior};
    ui::command_buffer commands;
    ui::routed_event event{};
    event.kind = ui::event_kind::pointer_down;
    const auto response = handler.on_event(event, commands);
    EXPECT_TRUE(response.capture_pointer);
    EXPECT_TRUE(response.focus);
    EXPECT_FALSE(response.stop);
}

/// @brief UI tick produces only deferred ViewModel updates and leaves tree commands empty.
TEST(ui_script_events, DispatchesLifecycleToSharedBehavior)
{
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    auto behavior = std::make_shared<scripting::session>(model);
    behavior->load("local count=model.field('count'); return {tick=function(dt) assert(dt==0.5); "
                   "model.add_integer(count,1) end}");
    model->begin_frame(1);
    behavior->begin_frame(1);
    event_handler handler{behavior};
    ui::command_buffer commands;
    commands.begin_frame(1);
    ui::routed_event event{};
    event.kind = ui::event_kind::tick;
    event.delta_seconds = 0.5F;
    handler.on_event(event, commands);
    EXPECT_TRUE(commands.seal().writes().empty());
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("count")), 1);
}
} // namespace atlas::ui_scripting::tests
