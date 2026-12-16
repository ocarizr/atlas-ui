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
void bind_script_contexts(local_entry& state)
{
    const auto bind = [&](const std::string& local)
    {
        if (state.script_contexts.contains(local))
        {
            return;
        }

        const auto name = "@entry/" + std::to_string(state.ticket.session) + "/" +
                          std::to_string(state.ticket.generation) + "/" + local;
        state.script_contexts.emplace(local, name);
        state.compiled->control->domain->bind_context(name, state.models.at(local));
    };

    if (const auto& behavior = state.compiled->value.script)
    {
        bind(behavior->script.model);
        for (const auto& route : behavior->events)
        {
            bind(route.model);
        }
    }

    for (const auto& node : state.compiled->value.elements)
    {
        if (node.script)
        {
            bind(node.script->model);
        }
    }
}

/// @brief Each native/Lua handler captures the entry's full association for scoped host delivery.
void bind_entry_nodes(entry_context& context, const std::shared_ptr<local_entry>& state,
                      const elements& ids)
{
    const auto& compiled = *state->compiled;
    const bool has_item = context.item().has_value();
    if (!has_item && !(compiled.standalone && compiled.value.script))
    {
        return;
    }

    bind_script_contexts(*state);
    if (compiled.value.script)
    {
        (void)make_widget_behavior(*compiled.value.script, *compiled.control->domain,
                                   [&](auto name)
                                   {
                                       return state->script_contexts.find(name)->second;
                                   });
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
            script =
                compiled.control->domain->create({assets::format_id(node.script->source.id),
                                                  state->script_contexts.at(node.script->model)});
        }

        if (node.interaction || node.focus || node.script || node.accessible || node.drag_source ||
            node.drop_target || !node.actions.empty() || !node.events.empty())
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
            context.bind(ids.at(node.id),
                         make_entry_handler(node, state->models, compiled.control->domain, script,
                                            node.events, dispatch, compiled.control->diagnostics),
                         node.interaction.value_or(
                             ui::interaction_options{true, true, node.parent.empty()}));
        }
    }

    const bool metadata =
        std::ranges::any_of(compiled.value.elements,
                            [](const auto& node)
                            {
                                return node.accessible || node.focus || node.focus_scope ||
                                       node.drag_source || node.drop_target ||
                                       !node.caption.empty() || !node.actions.empty() ||
                                       !node.events.empty();
                            });
    if (metadata)
    {
        auto& input = context.input();
        for (const auto& node : compiled.value.elements)
        {
            configure_accessibility(input, ids.at(node.id), node);
            configure_drag(input, ids.at(node.id), node);
        }

        configure_navigation(input, ids, compiled.value);
    }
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
        throw std::overflow_error("generated pending entry-state admission exhausted");
    }

    auto state = std::make_shared<local_entry>(shared_from_this(), context.ticket());
    context.retain(state);
    control->locals.push_back(state);
    elements ids;
    for (const auto& node : value.elements)
    {
        const auto target =
            node.parent.empty() ? context.root() : context.tree().create(ids.at(node.parent));
        ids.emplace(node.id, target);
        context.name(node.id, target);
        configure_element(context.tree(), target, node);
    }

    link_elements(context.tree(), ids, value);
    bind_entry_nodes(context, state, ids);
}

/// @brief Refresh only bound values and semantic tints; independent local visual state is retained.
void compiled_entry::refresh(entry_context& context)
{
    for (const auto& property : properties)
    {
        context.set(context.find(property.node), property.target,
                    property.binding ? property.binding->read(context.source(), context.item())
                                     : ui::property_value{context.item().has_value()});
    }

    const auto state = std::static_pointer_cast<local_entry>(context.resource(0));
    for (const auto& property : state->properties)
    {
        context.set(
            context.find(property.node), property.target,
            ui_mvvm::convert_property(property.model->read(property.field), property.target));
    }

    if (!palette)
    {
        return;
    }

    const auto selected = palette->snapshot();
    for (std::size_t i = 0; i < colors.size(); ++i)
    {
        const auto target = context.find(value.elements[i].id);
        if (colors[i].first)
        {
            auto style = context.tree().paint(target);
            style.color = selected->color(*colors[i].first);
            context.tree().set_paint(target, style);
        }

        if (colors[i].second)
        {
            auto style = context.tree().material(target);
            if (!style)
            {
                throw std::invalid_argument("generated material palette target has no material");
            }

            style->tint = selected->color(*colors[i].second);
            context.tree().set_material(target, *style);
        }
    }
}
} // namespace atlas::ui_content::detail
