/** @file @brief Validate and compose authored model actions and Lua behavior routes. */
#include "routes.hpp"
#include "storage.hpp"
#include <atlas/ui_content/flow.hpp>
#include <atlas/ui_scripting/event_handler.hpp>
#include <utility>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief One input registration combines ordered action routes with an optional Lua response.
class composite_handler final : public ui::input_handler
{
  public:
    /// @brief Dispatch existing adapters on the owner and preserve the Lua routing response.
    ui::event_response on_event(const ui::routed_event& event,
                                ui::command_buffer& commands) override
    {
        if (event.kind == ui::event_kind::pointer_cancel ||
            event.kind == ui::event_kind::capture_lost)
        {
            pressed = false;
        }

        const bool capture = event.phase == ui::route_phase::target &&
                             event.kind == ui::event_kind::pointer_down && !events.empty();
        if (capture)
        {
            pressed = true;
        }

        const bool click = event.phase == ui::route_phase::target &&
                           event.kind == ui::event_kind::pointer_up &&
                           std::exchange(pressed, false) && event.local.x >= 0 &&
                           event.local.y >= 0 && event.local.x < event.current_bounds.width &&
                           event.local.y < event.current_bounds.height;
        for (const auto& binding : events)
        {
            const bool activation = event.phase == ui::route_phase::target &&
                                    event.kind == ui::event_kind::action && event.action &&
                                    binding.input_action != 0 &&
                                    event.action->action == binding.input_action &&
                                    event.action->phase == input::action_phase::performed;
            const bool matches = (binding.event == authored_event::click &&
                                  (click || activation ||
                                   (event.kind == ui::event_kind::activate &&
                                    event.phase == ui::route_phase::target))) ||
                                 (binding.event == authored_event::focus_enter &&
                                  event.kind == ui::event_kind::focus_gained) ||
                                 (binding.event == authored_event::focus_exit &&
                                  event.kind == ui::event_kind::focus_lost);
            if (matches && dispatch_event)
            {
                dispatch_event(binding);
            }
        }

        if (event.phase == ui::route_phase::target && navigate)
        {
            for (const auto& route : navigation)
            {
                const bool matches =
                    route.action == 0 ? (event.kind == ui::event_kind::pointer_up ||
                                         event.kind == ui::event_kind::activate)
                                      : event.kind == ui::event_kind::action && event.action &&
                                            event.action->action == route.action &&
                                            event.action->phase == input::action_phase::performed;
                if (matches && navigate(route.transition))
                {
                    return {.stop = true};
                }
            }
        }

        for (const auto& action : actions)
        {
            (void)action->on_event(event, commands);
        }

        auto response = script ? script->on_event(event, commands) : ui::event_response{};
        response.capture_pointer |= capture;
        response.focus |= capture;
        return response;
    }

    std::vector<std::unique_ptr<ui_mvvm::action_handler>> actions; ///< Ordered model routes.
    std::unique_ptr<ui_scripting::event_handler> script; ///< One instance in the shared domain.
    std::vector<flow_control> navigation; ///< Graph-authored actions on this element.
    flow_dispatch navigate;               ///< Owner-only admission tied to one view generation.
    std::vector<event_action>
        events; ///< Owned bounded declarations remain stable through retirement.
    std::function<void(const event_action&)> dispatch_event; ///< Optional owner bridge.
    bool pressed = false; ///< Click requires a matching press and in-bounds release.
};

} // namespace

/// @brief Acquire a behavior source once per candidate domain.
bool register_behavior_source(assets::asset_ref source, scripting::domain& domain,
                              std::set<assets::asset_id>& registered, const construction& options)
{
    const auto name = assets::format_id(source.id);
    if (registered.insert(source.id).second)
    {
        const auto metadata = options.storage.try_describe(source);
        if (!metadata.has_value())
        {
            return false;
        }

        const auto& info = *metadata.value_if();
        const scripting::session_limits limits;
        auto text = acquire(info, limits.max_source_bytes, options);
        return text && domain
                           .try_register_source(
                               {name, info.revision, "@" + name + ".lua", std::move(*text)})
                           .has_value();
    }

    return true;
}

/// @brief Create a behavior from widget-local context names.
std::optional<scripting::instance_handle>
make_widget_behavior(const widget_behavior& behavior, scripting::domain& domain,
                     const std::function<std::string(std::string_view)>& context_name,
                     std::span<const authored_animation> animations)
{
    scripting::behavior_spec spec{assets::format_id(behavior.script.source.id),
                                  context_name(behavior.script.model)};
    for (const auto& route : behavior.events)
    {
        spec.events.push_back({context_name(route.model), route.event, route.handler});
    }

    std::set<std::string_view> handlers;
    for (const auto& animation : animations)
    {
        for (const auto& marker : animation.clip.markers)
        {
            if (marker.target == animation_event_target::script &&
                handlers.insert(marker.name).second)
            {
                spec.required_handlers.push_back(marker.name);
            }
        }
    }

    const auto created = domain.try_create(spec);
    if (!created.has_value())
    {
        return {};
    }

    return *created.value_if();
}

/// @brief Precompiled entry routes retain local models and share the UI's single Lua domain.
std::shared_ptr<ui::input_handler> make_entry_handler(
    const element& node, const model_map& models, const std::shared_ptr<scripting::domain>& domain,
    std::optional<scripting::instance_handle> script, std::span<const event_action> events,
    std::function<void(const event_action&)> dispatch, const diagnostics::services& destinations)
{
    auto handler = std::make_shared<composite_handler>();
    handler->events.assign(events.begin(), events.end());
    handler->dispatch_event = std::move(dispatch);
    handler->actions.reserve(node.actions.size());
    for (const auto& action : node.actions)
    {
        const auto model = models.find(action.model);
        if (model == models.end())
        {
            return {};
        }

        auto route = std::make_unique<ui_mvvm::action_handler>(
            model->second, std::span{&action.binding, 1}, destinations);
        if (!route->valid())
        {
            return {};
        }

        handler->actions.push_back(std::move(route));
    }

    if (script)
    {
        handler->script =
            std::make_unique<ui_scripting::event_handler>(domain, *script, destinations);
    }

    return handler;
}

/// @brief Authored routes resolve storage only during private construction.
std::shared_ptr<ui::input_handler> make_handler(const element& node, const model_map& models,
                                                const std::shared_ptr<scripting::domain>& domain,
                                                std::set<assets::asset_id>& registered,
                                                const construction& options,
                                                std::span<const event_action> events)
{
    std::optional<scripting::instance_handle> script;
    if (node.script)
    {
        if (!register_behavior_source(node.script->source, *domain, registered, options))
        {
            return {};
        }

        const auto created =
            domain->try_create({assets::format_id(node.script->source.id), node.script->model});
        if (!created.has_value())
        {
            return {};
        }

        script = *created.value_if();
    }

    auto handler = std::static_pointer_cast<composite_handler>(make_entry_handler(
        node, models, domain, script, events, options.dispatch_event, options.diagnostics));
    if (!handler)
    {
        return {};
    }

    for (const auto& route : options.navigation)
    {
        if (route.element == node.id)
        {
            handler->navigation.push_back(route);
        }
    }

    if (!handler->navigation.empty())
    {
        handler->navigate = options.navigate;
    }

    return handler;
}
} // namespace atlas::ui_content::detail
