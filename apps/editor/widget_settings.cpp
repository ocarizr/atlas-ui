/** @file @brief Root-independent widget script and typed model Event route authoring. */
#include "view_model_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Display names for exact Event argument types.
constexpr std::array types{"boolean", "integer", "number", "text"};
/// @brief Transparent widget settings labels.
constexpr std::array<float, 4> clear{0, 0, 0, 0};

/// @brief Preserve declared argument order in the displayed signature.
std::string signature(const mvvm::signal_definition& event)
{
    auto label = event.name + "(";
    std::string_view separator;
    for (const auto& parameter : event.parameters)
    {
        label += std::string{separator} + parameter.name + " " +
                 types[static_cast<std::size_t>(parameter.type)];
        separator = ", ";
    }

    return label + ")";
}
} // namespace

/// @brief Inspect and edit Lua routes owned by the whole widget.
void view_model_panel::append_widget_settings(panel_plan& plan, ui::layout_rect area,
                                              document_session& widget)
{
    command_owner_ = widget.identity();
    if (area.width < 148.F || area.height < 160.F)
    {
        return;
    }

    if (widget_owner_ != widget.identity())
    {
        widget_owner_ = widget.identity();
        script_choice_ = route_context_ = route_event_ = route_page_ = 0;
        route_handler_.clear();
        editing_.clear();
    }

    float y = area.y + 32.F;
    const auto row = [&]
    {
        const ui::layout_rect result{area.x + 8.F, y, area.width - 16.F, 23.F};
        y += 26.F;
        return result;
    };
    plan.controls.push_back({row(), clear, "Widget settings"});
    const auto& document = widget.document();
    if (document.models.empty())
    {
        plan.controls.push_back({row(), clear, "Attach a ViewModel to route Events"});
        plan.controls.push_back(
            {row(), clear, "Open ViewModels", {control_kind::view_model, "dock-open"}});
        return;
    }

    route_context_ %= document.models.size();
    const auto& context = document.models[route_context_];
    const auto scripts = repository_.browse(assets::asset_type::script);
    if (!scripts.empty())
    {
        script_choice_ %= scripts.size();
        const auto& selected = scripts[script_choice_];
        command(plan, row(), "Select Lua | " + selected.record.source.path, "widget:script-next",
                [this]
                {
                    ++script_choice_;
                });
        command(
            plan, row(), "Use script with " + context.name, "widget:use-script",
            [this, &widget, source = selected.record.reference, model = context.name]
            {
                auto behavior = widget.document().script.value_or(ui_content::widget_behavior{});
                behavior.script = {source, model};
                widget.set_widget_behavior(std::move(behavior), mount_());
            },
            !selected.missing);
    }

    const auto& behavior = document.script;
    if (!behavior)
    {
        plan.controls.push_back({row(), clear, "Choose a catalog Lua source"});
        command(plan, row(), "Model context | " + context.name, "widget:context",
                [this]
                {
                    ++route_context_;
                    route_event_ = 0;
                });
        return;
    }

    const auto script =
        std::ranges::find_if(scripts,
                             [&](const auto& entry)
                             {
                                 return entry.record.reference == behavior->script.source;
                             });
    plan.controls.push_back({row(), clear,
                             script == scripts.end() || script->missing
                                 ? "Unresolved Lua source"
                                 : "Widget Lua | " + script->record.source.path});
    command(plan, row(), "Remove script and routes", "widget:remove-script",
            [&widget]
            {
                widget.set_widget_behavior(std::nullopt);
            });
    command(plan, row(), "Event context | " + context.name, "widget:context",
            [this]
            {
                ++route_context_;
                route_event_ = 0;
            });
    const auto events = widget.model_events(context.name);
    if (!events.empty() && y + 78.F <= area.y + area.height)
    {
        route_event_ %= events.size();
        const auto& event = events[route_event_];
        command(plan, row(), signature(event), "widget:event",
                [this]
                {
                    ++route_event_;
                });
        field(plan, row(), "Lua handler", route_handler_, "widget:handler",
              [this](auto value)
              {
                  route_handler_ = value;
              });
        command(
            plan, row(), "Add widget Event route", "widget:add-route",
            [this, &widget, model = context.name, event_name = event.name]
            {
                auto next = *widget.document().script;
                next.events.push_back({model, event_name, route_handler_});
                widget.set_widget_behavior(std::move(next));
                route_handler_.clear();
            },
            !route_handler_.empty());
    }

    if (!behavior->events.empty() && y + 78.F <= area.y + area.height)
    {
        route_page_ %= behavior->events.size();
        const auto& route = behavior->events[route_page_];
        const auto declared = widget.model_events(route.model);
        const auto found = std::ranges::find(declared, route.event, &mvvm::signal_definition::name);
        command(plan, row(), route.model + "." + route.event + " → " + route.handler,
                "widget:next-route",
                [this]
                {
                    ++route_page_;
                });
        plan.controls.push_back(
            {row(), clear,
             found == declared.end() ? "Unresolved Event" : "Lua handler checked at Play"});
        command(plan, row(), "Remove Event route", "widget:remove-route",
                [this, &widget]
                {
                    auto next = *widget.document().script;
                    next.events.erase(next.events.begin() +
                                      static_cast<std::ptrdiff_t>(route_page_));
                    widget.set_widget_behavior(std::move(next));
                });
    }

    if (!status_.empty() && y + 23.F <= area.y + area.height)
    {
        plan.controls.push_back({row(), clear, status_});
    }
}
} // namespace atlas::editor
