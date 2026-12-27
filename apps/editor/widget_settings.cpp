/** @file @brief Root-independent widget script and typed model Event route authoring. */
#include "document_file.hpp"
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

/// @brief Resolve the latest saved source and inspect its explicit declarations.
std::string view_model_panel::widget_handler_error(assets::asset_ref script,
                                                   std::string_view handler) const
{
    const auto& records = repository_.snapshot().document().records;
    const auto source = std::ranges::find(records, script, &assets::asset_record::reference);
    if (source == records.end())
    {
        return "Unresolved Lua source";
    }

    const auto text = read_editor_source(repository_.locate(source->source), jobs_, sinks_);
    if (text.empty())
    {
        return "Cannot validate Lua handler";
    }

    const auto handlers = scripting::declared_event_handlers(text);
    return handlers && std::ranges::binary_search(*handlers, handler)
               ? std::string{}
               : "Unresolved Lua handler. Declare it with @atlas-handler in the saved source.";
}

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
        widget_page_ = widget_page::routes;
    }

    float y = area.y + 32.F;
    const auto row = [&]
    {
        const ui::layout_rect result{area.x + 8.F, y, area.width - 16.F, 23.F};
        y += 26.F;
        return result;
    };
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
    const auto& behavior = document.script;
    const auto scripts = repository_.browse(assets::asset_type::script);
    if (!behavior || widget_page_ == widget_page::script)
    {
        append_widget_script(plan, area, widget, context, scripts);
    }
    else if (widget_page_ == widget_page::add)
    {
        append_widget_route_draft(plan, area, widget, context);
    }
    else
    {
        append_widget_routes(plan, area, widget, scripts);
    }
}

/// @brief Select the document's Lua source and primary context.
void view_model_panel::append_widget_script(panel_plan& plan, ui::layout_rect area,
                                            document_session& widget,
                                            const ui_content::model_context& context,
                                            std::span<const asset_row> scripts)
{
    float y = area.y + 32.F;
    const auto row = [&]
    {
        const ui::layout_rect result{area.x + 8.F, y, area.width - 16.F, 23.F};
        y += 26.F;
        return result;
    };
    if (widget.document().script)
    {
        command(plan, row(), "Back to Event routes", "widget:routes",
                [this]
                {
                    widget_page_ = widget_page::routes;
                });
    }

    if (scripts.empty())
    {
        plan.controls.push_back({row(), clear, "Register a Lua source in Content Browser"});
        return;
    }

    script_choice_ %= scripts.size();
    const auto& selected = scripts[script_choice_];
    command(plan, row(), "Lua source | " + selected.record.source.path, "widget:script-next",
            [this]
            {
                ++script_choice_;
            });
    command(plan, row(), "Model context | " + context.name, "widget:context",
            [this]
            {
                ++route_context_;
                route_event_ = 0;
            });
    command(
        plan, row(), "Use selected script", "widget:use-script",
        [this, &widget, source = selected.record.reference, model = context.name]
        {
            auto next = widget.document().script.value_or(ui_content::widget_behavior{});
            next.script = {source, model};
            if (!widget.set_widget_behavior(std::move(next), mount_()))
            {
                status_ = "Widget script change rejected";
                return;
            }

            widget_page_ = widget_page::routes;
        },
        !selected.missing);
    if (widget.document().script && y + 23.F <= area.y + area.height)
    {
        command(plan, row(), "Remove script and routes", "widget:remove-script",
                [this, &widget]
                {
                    if (!widget.set_widget_behavior(std::nullopt))
                    {
                        status_ = "Widget script change rejected";
                        return;
                    }
                });
    }
}

/// @brief Edit the pending Event connection without altering the widget until admission.
void view_model_panel::append_widget_route_draft(panel_plan& plan, ui::layout_rect area,
                                                 document_session& widget,
                                                 const ui_content::model_context& context)
{
    const auto& behavior = widget.document().script;
    if (!behavior)
    {
        return;
    }

    const auto script = behavior->script.source;
    float y = area.y + 32.F;
    const auto row = [&]
    {
        const ui::layout_rect result{area.x + 8.F, y, area.width - 16.F, 23.F};
        y += 26.F;
        return result;
    };
    command(plan, row(), "Back to Event routes", "widget:routes",
            [this]
            {
                widget_page_ = widget_page::routes;
                editing_.clear();
            });
    command(plan, row(), "Event context | " + context.name, "widget:context",
            [this]
            {
                ++route_context_;
                route_event_ = 0;
            });
    const auto events = widget.model_events(context.name);
    if (events.empty())
    {
        plan.controls.push_back({row(), clear, "No Events in this context"});
        return;
    }

    route_event_ %= events.size();
    const auto& event = events[route_event_];
    command(plan, row(), event.name, "widget:event",
            [this]
            {
                ++route_event_;
            });
    plan.controls.back().help = signature(event);
    field(plan, row(), "Lua handler", route_handler_, "widget:handler",
          [this](auto value)
          {
              route_handler_ = value;
          });
    const auto error =
        route_handler_.empty() ? std::string{} : widget_handler_error(script, route_handler_);
    plan.controls.back().help = error.empty() ? "Name declared in the saved Lua source" : error;
    command(
        plan, row(), "Add widget Event route", "widget:add-route",
        [this, &widget, script, model = context.name, event_name = event.name]
        {
            const auto diagnostic = widget_handler_error(script, route_handler_);
            if (!diagnostic.empty())
            {
                status_ = diagnostic;
                return;
            }

            if (!widget.document().script)
            {
                status_ = "Widget script unavailable";
                return;
            }

            auto next = *widget.document().script;
            next.events.push_back({model, event_name, route_handler_});
            if (!widget.set_widget_behavior(std::move(next)))
            {
                status_ = "Widget script change rejected";
                return;
            }

            route_handler_.clear();
            route_page_ = widget.document().script->events.size() - 1;
            widget_page_ = widget_page::routes;
        },
        !route_handler_.empty() && error.empty());

    const auto& feedback = error.empty() ? status_ : error;
    if (!feedback.empty() && y + 23.F <= area.y + area.height)
    {
        plan.controls.push_back({row(), clear, feedback});
    }
}

/// @brief Show one complete authored Event route in the available Inspector.
void view_model_panel::append_widget_routes(panel_plan& plan, ui::layout_rect area,
                                            document_session& widget,
                                            std::span<const asset_row> scripts)
{
    float y = area.y + 32.F;
    const auto row = [&]
    {
        const ui::layout_rect result{area.x + 8.F, y, area.width - 16.F, 23.F};
        y += 26.F;
        return result;
    };
    const auto& behavior = widget.document().script;
    if (!behavior)
    {
        return;
    }

    const auto script =
        std::ranges::find_if(scripts,
                             [&](const auto& entry)
                             {
                                 return entry.record.reference == behavior->script.source;
                             });
    command(plan, row(),
            script == scripts.end() || script->missing
                ? "Unresolved Lua source"
                : "Widget Lua | " + script->record.source.path,
            "widget:edit-script",
            [this]
            {
                widget_page_ = widget_page::script;
            });
    command(plan, row(), "Add Event route…", "widget:draft-route",
            [this]
            {
                widget_page_ = widget_page::add;
            });
    if (!behavior->events.empty() && y + 130.F <= area.y + area.height)
    {
        route_page_ %= behavior->events.size();
        const auto& route = behavior->events[route_page_];
        const auto declared = widget.model_events(route.model);
        const auto found = std::ranges::find(declared, route.event, &mvvm::signal_definition::name);
        command(plan, row(),
                "Event route " + std::to_string(route_page_ + 1) + " / " +
                    std::to_string(behavior->events.size()),
                "widget:next-route",
                [this]
                {
                    ++route_page_;
                });
        plan.controls.push_back({row(), clear, "Context | " + route.model});
        plan.controls.push_back({row(), clear, route.event});
        plan.controls.back().help =
            found == declared.end() ? "Unresolved Event" : signature(*found);
        const auto error = widget_handler_error(behavior->script.source, route.handler);
        plan.controls.push_back(
            {row(), clear, error.empty() ? route.handler : "Unresolved | " + route.handler});
        plan.controls.back().help = error.empty() ? "Declared in saved Lua source" : error;
        command(plan, row(), "Remove Event route", "widget:remove-route",
                [this, &widget]
                {
                    if (!widget.document().script)
                    {
                        status_ = "Widget script unavailable";
                        return;
                    }

                    auto next = *widget.document().script;
                    if (route_page_ >= next.events.size())
                    {
                        status_ = "Widget event unavailable";
                        return;
                    }

                    next.events.erase(next.events.begin() +
                                      static_cast<std::ptrdiff_t>(route_page_));
                    if (!widget.set_widget_behavior(std::move(next)))
                    {
                        status_ = "Widget script change rejected";
                        return;
                    }
                });
    }

    if (!status_.empty() && y + 23.F <= area.y + area.height)
    {
        plan.controls.push_back({row(), clear, status_});
    }
}
} // namespace atlas::editor
