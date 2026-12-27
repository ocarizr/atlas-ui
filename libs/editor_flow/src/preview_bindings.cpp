/** @file @brief Generation-bound event/condition bridges resolved privately before publication. */
#include "preview_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor_flow
{
namespace
{
/// @brief A wrapped load configures a private composition before the manager can publish it.
class configured_load final : public ui_content::flow_load
{
  public:
    configured_load(std::unique_ptr<ui_content::flow_load> source,
                    std::function<std::string(ui_content::instance&)> prepare)
        : source_{std::move(source)}, prepare_{std::move(prepare)}
    {

    } ///< Retain no worker access to runtime or mutable UI state.

    ui_content::flow_load_result poll() override
    {
        if (!source_)
        {
            return ui_content::flow_load_result::failure(
                std::string{"Flow loader returned no request"});
        }

        auto loaded = source_->poll();
        if (loaded.has_value() && *loaded.value_if())
        {
            auto error = prepare_(**loaded.value_if());
            if (!error.empty())
            {
                return ui_content::flow_load_result::failure(std::move(error));
            }
        }

        return loaded;
    } ///< Setup completes before handing the view to Flow publication.
  private:
    std::unique_ptr<ui_content::flow_load> source_; ///< Cancelable streamer acquisition.
    std::function<std::string(ui_content::instance&)>
        prepare_; ///< Owner callback, never a job closure.
};

/// @brief Preflight the evaluator's executable subset without executing user predicates.
std::string executable(const authored_condition& node, std::size_t& count)
{
    if (++count > 64)
    {
        return "Preview condition evaluator supports 64 nodes";
    }

    if (node.callable.empty() && node.children.empty())
    {
        return "Preview condition group must not be empty";
    }

    for (const auto& child : node.children)
    {
        auto error = executable(child, count);
        if (!error.empty())
        {
            return error;
        }
    }

    return {};
}

/// @brief Scope route permission to the loaded screen or its explicitly named child region.
std::string binding_screen(const ui_content::event_action& action, std::string_view owner,
                           const ui_content::flow_document& graph)
{
    if (action.screen.empty() || action.screen == owner)
    {
        return std::string{owner};
    }

    const auto region =
        std::ranges::find(graph.regions, action.region, &ui_content::flow_region::id);
    const auto target =
        std::ranges::find(graph.screens, action.screen, &ui_content::flow_screen::id);
    if (region == graph.regions.end() || region->owner != owner || region->host.empty() ||
        target == graph.screens.end() || target->region != region->id)
    {
        return {};
    }

    return target->id;
}

/// @brief Check that authored focus targets and submenu hosts match the loaded view.
std::string screen_error(const ui_content::flow_document& graph, const std::string& screen,
                         ui_content::instance& view)
{
    const auto definition = std::ranges::find(graph.screens, screen, &ui_content::flow_screen::id);
    if (definition == graph.screens.end())
    {
        return "Unknown preview screen";
    }

    if (!ui_content::validate_presentation(view.presentation(), definition->asset.type))
    {
        return "Wrong Flow screen presentation";
    }

    if (!definition->focus.empty() && !view.find(definition->focus).generation)
    {
        return "Missing Flow focus target";
    }

    for (const auto& region : graph.regions)
    {
        if (region.owner != screen || region.host.empty())
        {
            continue;
        }

        const auto host = view.find(region.host);
        if (!host.generation || std::holds_alternative<ui::leaf_layout>(view.tree().panel(host)))
        {
            return "Flow submenu host must be a panel";
        }

        for (auto node = host; node.generation; node = view.tree().parent(node))
        {
            const auto style = view.tree().paint(node);
            if (style.scale != ui::layout_point{1, 1} || style.rotation != 0)
            {
                return "Flow submenu host scale/rotation requires a transformed surface adapter";
            }
        }
    }

    return {};
}
} // namespace

/// @brief Bind generation-checked schemas once in each actual screen's model/domain context.
std::string preview::impl::runtime::prepare(const std::string& screen, ui_content::instance& view)
{
    diagnostics::operation_measurement scope{sinks, {"editor.flow.preview.bind", "editor.flow"}};
    const auto& graph = candidate.graph();
    auto error = screen_error(graph, screen, view);
    if (!error.empty())
    {
        scope.fail();
        return error;
    }

    if (registration && !registration(view.scripts()))
    {
        scope.fail();
        return "Flow callable registration rejected";
    }

    document source;
    source.id = "preview";
    source.graph = graph;
    for (const auto& predicate : candidate.conditions())
    {
        const auto edge = std::ranges::find(graph.transitions, predicate.transition,
                                            &ui_content::flow_transition::id);
        if (edge == graph.transitions.end())
        {
            scope.fail();
            return "Unknown Flow predicate route";
        }

        if (edge->from != screen)
        {
            continue;
        }

        std::size_t count = 0;
        binding_route = edge->id;
        error = executable(predicate.expression, count);
        if (!error.empty())
        {
            scope.fail();
            return error;
        }

        binding_route = {};
        source.conditions.push_back(predicate);
    }

    const auto bindings = resolve_conditions(source, view.scripts());
    if (!bindings)
    {
        scope.fail();
        return "Unresolved Flow predicate";
    }

    guards.insert_or_assign(
        &view, ui_content::make_flow_guard_evaluator(view.scripts(), graph, *bindings));
    error = prepare_actions(screen, view);
    if (!error.empty())
    {
        scope.fail();
    }

    return error;
}

/// @brief Compile typed UI actions separately from outgoing predicate resolution.
std::string preview::impl::runtime::prepare_actions(const std::string& screen,
                                                    ui_content::instance& view)
{
    const auto& graph = candidate.graph();
    const auto descriptors = view.scripts().callable_descriptors();
    auto& resolved = actions[&view];
    resolved.clear();
    for (const auto& action : view.event_bindings())
    {
        const auto origin = binding_screen(action, screen, graph);
        if (origin.empty())
        {
            return "Event action escapes its active Flow instance/region";
        }

        if (action.action == "atlas.navigate_to")
        {
            const auto edge = std::ranges::find(graph.transitions, action.route,
                                                &ui_content::flow_transition::id);
            if (edge == graph.transitions.end() || edge->from != origin || !edge->enabled)
            {
                return "Event navigation requires its exact graph-permitted route";
            }

            if (!action.region.empty())
            {
                const auto region =
                    std::ranges::find(graph.regions, action.region, &ui_content::flow_region::id);
                const auto target =
                    std::ranges::find(graph.screens, edge->to, &ui_content::flow_screen::id);
                if (region == graph.regions.end() || target == graph.screens.end() ||
                    target->region != region->id ||
                    target->asset.type != assets::asset_type::submenu ||
                    edge->operation != ui_content::flow_operation::replace)
                {
                    return "Tab action requires a same-region submenu replace route";
                }
            }
        }
        else if (action.action != "atlas.exit_menu" && action.action != "atlas.close_popup")
        {
            const auto entry =
                std::ranges::find(descriptors, action.action, &scripting::callable_descriptor::id);
            if (entry == descriptors.end() || entry->kind != scripting::callable_kind::action)
            {
                return "Missing preview action descriptor: " + action.action;
            }

            if (!validate_arguments(*entry, action.arguments))
            {
                return "Invalid Flow action arguments";
            }

            const auto binding = view.scripts().bind_callable(action.action, action.context);
            if (!view.scripts().callable_current(binding))
            {
                return "Missing Flow action registration";
            }

            resolved[{action.action, action.context}] = binding;
            continue;
        }

        if (!action.arguments.empty())
        {
            return "Built-in navigation has no scalar arguments";
        }
    }

    return {};
}

/// @brief Execute callbacks only in the originating UI frame; built-ins stage navigation demands.
bool preview::impl::runtime::dispatch(const std::string& screen, ui_content::instance& view,
                                      const ui_content::event_action& action)
{
    if (!flow || suppress_actions)
    {
        return true;
    } // Private preflight never runs user input.

    const auto source_view = live.find(screen);
    if (source_view == live.end() || source_view->second != &view || !eligible.contains(screen))
    {
        return true;
    }

    const auto origin = binding_screen(action, screen, candidate.graph());
    if (!eligible.contains(origin))
    {
        return true;
    } // A tab declaration for an inactive submenu is not a live route origin.

    if (action.action == "atlas.navigate_to" || action.action == "atlas.exit_menu" ||
        action.action == "atlas.close_popup")
    {
        if (!navigation)
        {
            navigation = action;
            navigation->screen = origin;
        }
    }
    else
    {
        const auto registered = actions.find(&view);
        if (registered == actions.end())
        {
            return false;
        }

        const auto binding = registered->second.find({action.action, action.context});
        return binding != registered->second.end() &&
               view.scripts().invoke_action(binding->second, action.arguments);
    }

    return true;
}

/// @brief Revalidate outgoing conditions against the current source, including publication time.
ui_content::flow_decision preview::impl::runtime::guard(const ui_content::flow_transition& edge)
{
    if (!flow)
    {
        return ui_content::flow_decision::failure(
            std::string{"Guard requires a live preview manager"});
    }

    if (const auto item = live.find(edge.from); item != live.end())
    {
        const auto evaluator = guards.find(item->second);
        if (evaluator == guards.end())
        {
            return ui_content::flow_decision::failure(std::string{"Missing Flow guard"});
        }

        auto result = evaluator->second(edge);
        if (!result.has_value())
        {
            return result;
        }

        if (evaluated.size() == 64)
        {
            evaluated.erase(evaluated.begin());
        }

        evaluated.emplace_back(edge.id, *result.value_if());
        return result;
    }

    return ui_content::flow_decision::failure(
        std::string{"Guard source is not actively presented"});
}

/// @brief Each instance retains its own endpoint even when one asset appears in several nodes.
ui_content::flow_loader preview::impl::runtime::factory()
{
    return [this](ui_content::flow_load_request request)
    {
        auto endpoint = std::make_shared<ui_content::instance*>(nullptr);
        auto screen = request.screen;
        request.dispatch_event = [this, screen, endpoint](const ui_content::event_action& action)
        {
            if (*endpoint && !event_failed && !dispatch(screen, **endpoint, action))
            {
                event_failed = true;
            }
        };
        return std::make_unique<configured_load>(
            loader(std::move(request)),
            [this, screen, endpoint](ui_content::instance& view)
            {
                auto error = prepare(screen, view);
                if (error.empty())
                {
                    *endpoint = &view;
                }

                return error;
            });
    };
}
} // namespace atlas::editor_flow
