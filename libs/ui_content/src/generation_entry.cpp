/** @file @brief Reusable nested widget construction with isolated local models and input metadata.
 */
#include "accessibility_content.hpp"
#include "drag_content.hpp"
#include "generation_runtime.hpp"
#include "navigation_content.hpp"
#include "routes.hpp"
#include "tree_build.hpp"
#include <algorithm>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Generated Lua names cannot collide with the authored ASCII identifier namespace.
bool bind_script_contexts(local_entry& state)
{
    const auto bind = [&](const std::string& local)
    {
        if (state.script_contexts.contains(local))
        {
            return true;
        }

        const auto name = "@entry/" + std::to_string(state.ticket.session) + "/" +
                          std::to_string(state.ticket.generation) + "/" + local;
        const auto model = state.models.find(local);
        if (model == state.models.end() ||
            !state.compiled->control->domain->bind_context(name, model->second))
        {
            return false;
        }

        state.script_contexts.emplace(local, name);
        return true;
    };

    if (const auto& behavior = state.compiled->value.script)
    {
        if (!bind(behavior->script.model))
        {
            return false;
        }

        for (const auto& route : behavior->events)
        {
            if (!bind(route.model))
            {
                return false;
            }
        }
    }

    for (const auto& node : state.compiled->value.elements)
    {
        if (node.script)
        {
            if (!bind(node.script->model))
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Reject malformed event, accessibility and focus metadata on the unpublished draft.
void bind_entry_metadata(entry_context& context, const elements& ids,
                         const compiled_entry& compiled)
{
    const bool metadata =
        std::ranges::any_of(compiled.value.elements,
                            [](const auto& node)
                            {
                                return node.text_box || node.accessible || node.focus ||
                                       node.focus_scope || node.drag_source || node.drop_target ||
                                       !node.caption.empty() || !node.actions.empty() ||
                                       !node.events.empty();
                            });
    if (metadata)
    {
        auto& input = context.input();
        for (const auto& node : compiled.value.elements)
        {
            if (!configure_accessibility(
                    input, ids.at(node.id), node,
                    compiled.fonts.contains(node.id) ? compiled.fonts.at(node.id) : nullptr) ||
                !configure_drag(input, ids.at(node.id), node))
            {
                context.reject();
                return;
            }
        }

        if (!configure_navigation(input, ids, compiled.value))
        {
            context.reject();
        }
    }
}

/// @brief Standalone text fields own input even without a collection item.
bool bind_placement_fields(entry_context& context, const compiled_entry& compiled,
                           const elements& ids)
{
    for (const auto& node : compiled.value.elements)
    {
        if (!node.text_box)
        {
            continue;
        }

        const auto target = ids.at(node.id);
        context.bind(target, {}, node.interaction.value_or(ui::interaction_options{}));
        if (!configure_accessibility(context.input(), target, node,
                                     compiled.fonts.contains(node.id) ? compiled.fonts.at(node.id)
                                                                      : nullptr))
        {
            return false;
        }
    }

    return true;
}

/// @brief Each native/Lua handler captures the entry's full association for scoped host delivery.
void bind_entry_nodes(entry_context& context, const std::shared_ptr<local_entry>& state,
                      const elements& ids)
{
    const auto& compiled = *state->compiled;
    const bool has_item = context.item().has_value();
    if (!has_item && compiled.standalone && !bind_placement_fields(context, compiled, ids))
    {
        context.reject();
        return;
    }

    if (!has_item && !(compiled.standalone && compiled.value.script))
    {
        return;
    }

    if (!bind_script_contexts(*state))
    {
        context.reject();
        return;
    }

    if (compiled.value.script)
    {
        state->widget_behavior = make_widget_behavior(
            *compiled.value.script, *compiled.control->domain,
            [&](auto name)
            {
                return state->script_contexts.find(name)->second;
            },
            compiled.value.animations);
        if (!state->widget_behavior)
        {
            context.reject();
            return;
        }
    }

    if (!has_item)
    {
        return;
    }

    for (const auto& node : compiled.value.elements)
    {
        std::optional<scripting::instance_handle> script;
        if (node.script)
        {
            const auto result = compiled.control->domain->try_create(
                {assets::format_id(node.script->source.id),
                 state->script_contexts.at(node.script->model)});
            if (!result.has_value())
            {
                context.reject();
                return;
            }

            script = *result.value_if();
        }

        if (node.text_box || node.interaction || node.focus || node.script || node.accessible ||
            node.drag_source || node.drop_target || !node.actions.empty() || !node.events.empty())
        {
            const auto dispatch = [scoped = compiled.dispatch_entry, plain = compiled.dispatch,
                                   ticket = state->ticket](const event_action& event)
            {
                if (scoped)
                {
                    scoped(ticket, event);
                }
                else if (plain)
                {
                    plain(event);
                }
            };
            auto handler = make_entry_handler(node, state->models, compiled.control->domain, script,
                                              node.events, dispatch, compiled.control->diagnostics);
            if (!handler)
            {
                context.reject();
                return;
            }

            context.bind(ids.at(node.id), std::move(handler),
                         node.interaction.value_or(
                             ui::interaction_options{true, true, node.parent.empty()}));
        }
    }

    bind_entry_metadata(context, ids, compiled);
}
} // namespace

/// @brief Create fresh state exactly once; later reorder/field changes retain these objects.
void compiled_entry::create(entry_context& context)
{
    std::erase_if(control->locals,
                  [](const auto& state)
                  {
                      return state.expired();
                  });
    if (control->locals.size() == control->limits.max_cells * 2)
    {
        context.reject();
        return;
    }

    auto state = std::make_shared<local_entry>(shared_from_this(), context.ticket());
    if (!state->ready)
    {
        context.reject();
        return;
    }

    context.retain(state);
    control->locals.push_back(state);
    elements ids;
    for (const auto& node : value.elements)
    {
        const auto target =
            node.parent.empty() ? context.root() : context.tree().create(ids.at(node.parent));
        ids.emplace(node.id, target);
        context.name(node.id, target);
        if (!configure_element(context.tree(), target, node))
        {
            context.reject();
            return;
        }
    }

    if (!link_elements(context.tree(), ids, value))
    {
        context.reject();
        return;
    }

    bind_entry_nodes(context, state, ids);
}

/// @brief Refresh only bound values and semantic tints; independent local visual state is retained.
void compiled_entry::refresh(entry_context& context)
{
    for (const auto& property : properties)
    {
        const auto value_to_set =
            property.binding ? property.binding->read(context.source(), context.item())
                             : std::optional<ui::property_value>{context.item().has_value()};
        if (!value_to_set)
        {
            context.reject();
            return;
        }

        context.set(context.find(property.node), property.target, *value_to_set);
    }

    const auto state = std::static_pointer_cast<local_entry>(context.resource(0));
    if (!state)
    {
        context.reject();
        return;
    }

    for (const auto& property : state->properties)
    {
        const auto raw = property.model->read(property.field);
        if (!raw)
        {
            context.reject();
            return;
        }

        auto converted = ui_mvvm::convert_property(*raw, property.target);
        if (!converted)
        {
            context.reject();
            return;
        }

        context.set(context.find(property.node), property.target, std::move(*converted));
    }

    if (!palette)
    {
        return;
    }

    const auto selected = palette->snapshot();
    if (!selected)
    {
        return;
    }

    for (std::size_t i = 0; i < colors.size(); ++i)
    {
        const auto target = context.find(value.elements[i].id);
        if (colors[i].first)
        {
            auto style = context.tree().paint(target);
            const auto color = selected->try_color(*colors[i].first);
            if (!color)
            {
                context.reject();
                return;
            }

            style.color = *color;
            if (!context.tree().set_paint(target, style))
            {
                context.reject();
                return;
            }
        }

        if (colors[i].second)
        {
            auto style = context.tree().material(target);
            if (!style)
            {
                context.reject();
                return;
            }

            const auto color = selected->try_color(*colors[i].second);
            if (!color)
            {
                context.reject();
                return;
            }

            style->tint = *color;
            if (!context.tree().set_material(target, *style))
            {
                context.reject();
                return;
            }
        }
    }
}
} // namespace atlas::ui_content::detail
