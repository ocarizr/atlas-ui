/** @file @brief Shared interpreter instances and independent application-domain lifetimes. */
#include <array>
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Instance locals and globals stay isolated while both use the same physical interpreter.
TEST(script_domain, InstancesShareInterpreterWithoutSharingBehaviorState)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile({"state"}));
    domain ui;
    ui.bind_context("hud", model);
    ui.register_source({"counter", 1, "@counter.lua",
                        "local count=0; return {tick=function() count=count+1; return count end}"});
    auto first = ui.create({"counter", "hud"});
    auto second = ui.create({"counter", "hud"});
    model->begin_frame(1);
    ui.begin_frame(1);
    EXPECT_EQ(std::get<std::int64_t>(ui.call(first, "tick").at(0)), 1);
    EXPECT_EQ(std::get<std::int64_t>(ui.call(first, "tick").at(0)), 2);
    EXPECT_EQ(std::get<std::int64_t>(ui.call(second, "tick").at(0)), 1);
    EXPECT_EQ(ui.inspect().interpreters, 1);
    EXPECT_EQ(ui.inspect().instances, 2);
}

/// @brief Closing a UI instance never stops an independently owned application interpreter.
TEST(script_domain, ApplicationDomainOutlivesPresentation)
{
    auto ui_model = std::make_shared<mvvm::view_model>(mvvm::compile({"ui"}));
    auto app_model = std::make_shared<mvvm::view_model>(mvvm::compile({"application"}));
    domain ui, application;
    ui.bind_context("ui", ui_model);
    application.bind_context("state", app_model);
    source_asset source{"counter", 1, "@counter.lua",
                        "local count=0; return {tick=function() count=count+1; return count end}"};
    ui.register_source(source);
    application.register_source(source);
    auto menu = ui.create({"counter", "ui"});
    auto simulation = application.create({"counter", "state"});
    ui_model->begin_frame(1);
    app_model->begin_frame(1);
    ui.begin_frame(1);
    application.begin_frame(1);
    ui.remove(menu);
    EXPECT_THROW(ui.call(menu, "tick"), std::invalid_argument);
    EXPECT_EQ(std::get<std::int64_t>(application.call(simulation, "tick").at(0)), 1);
    auto reopened = ui.create({"counter", "ui"});
    EXPECT_EQ(std::get<std::int64_t>(ui.call(reopened, "tick").at(0)), 1);
    EXPECT_NE(reopened.sequence, menu.sequence);
    EXPECT_THROW(application.call(reopened, "tick"), std::invalid_argument);
}

/// @brief Authored routes deliver typed arguments once and follow instance enable/reload lifetime.
TEST(script_domain, AuthoredEventRoutesRetireAndRebuildWithTheBehavior)
{
    auto model = std::make_shared<mvvm::view_model>(mvvm::compile(
        {"hud",
         {},
         {},
         {{"changed",
           {{"shown", mvvm::value_type::boolean}, {"label", mvvm::value_type::text}}}}}));
    domain ui;
    ui.bind_context("hud", model);
    ui.register_source({"widget", 1, "@widget.lua", R"lua(
        local count, label = 0, ''
        return {
            changed = function(shown, text) if shown then count, label = count + 1, text end end,
            read = function() return count, label end
        }
    )lua"});
    auto active = ui.create({"widget", "hud", {{"hud", "changed", "changed"}}});
    const auto sibling = ui.create({"widget", "hud"});
    model->begin_frame(1);
    ui.begin_frame(1);
    const auto event = model->description().event("changed");
    const std::array<mvvm::value, 2> args{true, std::string{"ready"}};
    model->emit(event, args);
    model->flush();
    EXPECT_EQ(ui.call(active, "read"),
              (std::vector<mvvm::value>{std::int64_t{1}, std::string{"ready"}}));
    EXPECT_EQ(std::get<std::int64_t>(ui.call(sibling, "read").front()), 0);
    ui.set_enabled(active, false);
    model->emit(event, args);
    model->flush();
    ui.set_enabled(active, true);
    EXPECT_EQ(std::get<std::int64_t>(ui.call(active, "read").front()), 1);
    const auto old = active;
    active = ui.reload(active);
    EXPECT_THROW(ui.call(old, "read"), std::invalid_argument);
    model->emit(event, args);
    model->flush();
    EXPECT_EQ(std::get<std::int64_t>(ui.call(active, "read").front()), 1);
    ui.register_source({"widget", 2, "@widget.lua", "return {}"});
    EXPECT_THROW(ui.reload(active), std::invalid_argument);
    model->emit(event, args);
    model->flush();
    EXPECT_EQ(std::get<std::int64_t>(ui.call(active, "read").front()), 2);
    ui.remove(active);
    EXPECT_NO_THROW(model->flush());
}
} // namespace atlas::scripting::tests
