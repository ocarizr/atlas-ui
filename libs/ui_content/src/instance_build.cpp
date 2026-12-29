#include "drag_content.hpp"
#include <atlas/diagnostics/services.hpp>
/** @file @brief Prepare a complete tree, model graph and shared-domain candidate. */
#include "accessibility_content.hpp"
#include "document_validation.hpp"
#include "instance_state.hpp"
#include "material_sources.hpp"
#include "navigation_content.hpp"
#include "routes.hpp"
#include <atlas/ui_content/flow.hpp>

namespace atlas::ui_content
{
namespace
{
/// @brief Size initial capacities to the bounded authored hierarchy and binding counts.
std::size_t element_capacity(const document& source, const construction& options)
{
    if (std::ranges::none_of(source.elements,
                             [](const auto& node)
                             {
                                 return node.generation.has_value() || node.widget.has_value();
                             }))
    {
        return source.elements.size();
    }

    const auto& limits = options.generation;
    const auto virtual_hosts = static_cast<std::size_t>(
        std::ranges::count_if(source.elements,
                              [](const auto& node)
                              {
                                  return node.generation && node.generation->policy.virtualization;
                              }));
    const auto overhead = virtual_hosts ? virtual_hosts + limits.max_cells : 0;
    if (!limits.max_cells || limits.max_cells > 4096 || !limits.max_nodes_per_cell ||
        limits.max_nodes_per_cell > 4096 || source.elements.size() + overhead > 65536 ||
        limits.max_cells > (65536 - source.elements.size() - overhead) / limits.max_nodes_per_cell)
    {
        return {};
    }

    return source.elements.size() + overhead + limits.max_cells * limits.max_nodes_per_cell;
}

/// @brief Reserve authored nodes plus the explicitly bounded generated subtree capacity.
ui::tree_limits tree_limits(const document& source, const construction& options)
{
    ui::tree_limits limits;
    limits.max_elements = static_cast<std::uint32_t>(element_capacity(source, options));
    limits.commands.max_commands =
        std::min(std::max(limits.commands.max_commands, std::size_t{limits.max_elements} * 5),
                 std::size_t{65536});
    return limits;
}

/// @brief Count actual subscriptions per named context before creating any adapter.
auto binding_counts(const document& source)
{
    std::map<std::string_view, std::size_t> counts;
    for (const auto& node : source.elements)
    {
        for (const auto& property : node.properties)
        {
            ++counts[property.model];
        }
    }

    return counts;
}
} // namespace

/// @brief Install subscriptions and handlers only inside the private candidate.
instance::impl::impl(const document& source, const construction& options,
                     detail::model_map admitted)
    : tree{tree_limits(source, options), options.memory, options.diagnostics},
      elements{detail::build_tree(tree, source)}, models{std::move(admitted)},
      domain{std::make_shared<scripting::domain>(scripting::session_limits{}, options.memory,
                                                 options.diagnostics, options.script_diagnostics)},
      events{options.memory ? options.memory.get() : std::pmr::get_default_resource()},
      input{tree,
            {.max_nodes = element_capacity(source, options),
             .max_bindings = element_capacity(source, options)},
            options.memory,
            options.diagnostics},
      diagnostics{options.diagnostics}, presentation{source.presentation}
{
    for (const auto& service : options.services)
    {
        if (!domain->register_service(service))
        {
            return;
        }
    }

    const auto counts = binding_counts(source);
    auto producer = detail::animation_producer;
    for (const auto& context : source.models)
    {
        model_order.push_back(context.name);
        const auto& model = models.at(context.name);
        if (!domain->bind_context(context.name, model))
        {
            return;
        }

        if (const auto count = counts.find(context.name); count != counts.end())
        {
            bindings.emplace(context.name,
                             std::make_unique<ui_mvvm::binding_session>(
                                 tree, model, ++producer, ui_mvvm::binding_limits{count->second},
                                 options.memory, diagnostics));
        }
    }

    if (elements.size() != source.elements.size() || !bind_elements(source, options))
    {
        return;
    }

    admitted_ = bind_palette(source, options.palette);
    if (!admitted_)
    {
        return;
    }

    if (std::ranges::any_of(source.elements,
                            [](const auto& node)
                            {
                                return node.generation.has_value() || node.widget.has_value();
                            }))
    {
        generated = std::make_unique<detail::generation_runtime>(tree, input, source, elements,
                                                                 options, models, domain);
        material_dependencies.insert(generated->dependencies.begin(),
                                     generated->dependencies.end());
        material_shaders.insert(material_shaders.end(), generated->shaders.begin(),
                                generated->shaders.end());
        events.insert(events.end(), generated->events.begin(), generated->events.end());
    }
}

/// @brief Resolve binding targets once, retaining their runtime reverse-write handles privately.
bool instance::impl::bind_properties(const element& node, ui::element_handle target)
{
    for (const auto& property : node.properties)
    {
        auto& binding = *bindings.at(property.model);
        const auto token = binding.bind(target, property.binding);
        if (!token.session)
        {
            return false;
        }

        properties.emplace(std::pair{target.index, property.binding.target},
                           bound_property{&binding, token});
    }

    return true;
}

/// @brief Register a standalone widget script before wiring its child routes.
bool instance::impl::bind_widget(const document& source, const construction& options,
                                 std::set<assets::asset_id>& registered)
{
    if (!options.activate_widget_behavior || !source.script)
    {
        return true;
    }

    if (!detail::register_behavior_source(source.script->script.source, *domain, registered,
                                          options))
    {
        return false;
    }

    widget_behavior = detail::make_widget_behavior(
        *source.script, *domain,
        [](auto name)
        {
            return std::string{name};
        },
        source.animations);
    return static_cast<bool>(widget_behavior);
}

/// @brief Resolve and validate authored material and texture dependencies before binding input.
bool instance::impl::bind_material(const element& node, ui::element_handle target,
                                   detail::material_sources& materials, const construction& options)
{
    auto texture = node.texture;
    if (node.material)
    {
        const auto* material = materials.resolve(*node.material);
        if (!material)
        {
            return false;
        }

        if (!tree.set_material(target, material->style))
        {
            return false;
        }

        texture = material->texture;
    }

    if (texture)
    {
        if (!options.storage.try_describe(*texture).has_value())
        {
            return false;
        }

        textures.emplace(node.id, *texture);
    }

    return true;
}

/// @brief Resolve texture references, input policies, model routes, and isolated Lua behaviors.
bool instance::impl::bind_elements(const document& source, const construction& options)
{
    std::set<std::string_view> navigation;
    for (const auto& route : options.navigation)
    {
        if (!options.navigate || !elements.contains(route.element))
        {
            return false;
        }

        navigation.insert(route.element);
    }

    std::set<assets::asset_id> registered;
    if (!bind_widget(source, options, registered))
    {
        return false;
    }

    detail::material_sources materials{options};
    if (!materials.valid())
    {
        return false;
    }

    std::size_t event_count = 0;
    for (const auto& node : source.elements)
    {
        event_count += node.events.size();
    }

    events.reserve(event_count);
    for (const auto& node : source.elements)
    {
        events.insert(events.end(), node.events.begin(), node.events.end());
        const auto target = elements.at(node.id);
        if (!bind_properties(node, target))
        {
            return false;
        }

        if (!bind_material(node, target, materials, options))
        {
            return false;
        }

        if (!(node.generation && node.generation->policy.virtualization) &&
            (node.text_box || node.drag_source || node.drop_target || node.accessible ||
             node.focus || node.interaction || !node.actions.empty() || !node.events.empty() ||
             node.script || navigation.contains(node.id)))
        {
            const auto event_bindings =
                std::span<const event_action>{events}.last(node.events.size());
            auto handler =
                detail::make_handler(node, models, domain, registered, options, event_bindings);
            if (!handler)
            {
                return false;
            }

            if (!input.bind(target, std::move(handler),
                            node.interaction.value_or(ui::interaction_options{})))
            {
                return false;
            }
        }

        std::optional<ui::text_box_options> styled;
        if (node.text_box && node.text_box->preset)
        {
            styled = materials.typography(*node.text_box);
            if (!styled)
            {
                return false;
            }
        }

        if (!detail::configure_accessibility(input, target, node, materials.font(node),
                                             styled ? &*styled : nullptr) ||
            !detail::configure_drag(input, target, node))
        {
            return false;
        }
    }

    if (!detail::configure_navigation(input, elements, source))
    {
        return false;
    }

    material_dependencies = std::move(materials.dependencies);
    material_shaders = std::move(materials.shaders);
    return true;
}

/// @brief Validate all inputs before the candidate can become the active UI.
std::unique_ptr<instance> instance::build(const document& source, const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.content.build", "ui.content"}};
    if (!detail::validate(source) || !element_capacity(source, options))
    {
        scope.fail();
        return {};
    }

    if (source.item_context)
    {
        scope.fail();
        return {};
    }

    if (options.reads.cancellation.stop_requested())
    {
        scope.fail();
        return {};
    }

    auto models = detail::make_models(source, options);
    if (!models)
    {
        scope.fail();
        return {};
    }

    auto state = std::make_unique<impl>(source, options, std::move(*models));
    if (!state->admitted_ || (state->generated && !state->generated->ready()))
    {
        scope.fail();
        return {};
    }

    if (options.reads.cancellation.stop_requested())
    {
        scope.fail();
        return {};
    }

    state->dispatch_animation_event = options.dispatch_animation_event;
    auto result = std::unique_ptr<instance>{new instance{std::move(state)}};
    if (result->impl_->generated)
    {
        result->impl_->generated->bind_animation_player(*result);
    }

    for (const auto& animation : source.animations)
    {
        if (animation.clip.tracks.empty() && animation.clip.markers.empty())
        {
            continue;
        }

        if (!result->register_animation(animation.id, animation.clip))
        {
            scope.fail();
            return {};
        }

        if (!animation.trigger_model.empty())
        {
            if (options.activate_widget_behavior)
            {
                if (!result->bind_animation_action(
                        {animation.trigger_model, animation.trigger_action}, animation.clip))
                {
                    scope.fail();
                    return {};
                }
            }
            else
            {
                const auto* context = result->try_model(animation.trigger_model);
                if (!context || !context->description().action(animation.trigger_action).schema)
                {
                    scope.fail();
                    return {};
                }
            }
        }
    }

    return result;
}
} // namespace atlas::ui_content
