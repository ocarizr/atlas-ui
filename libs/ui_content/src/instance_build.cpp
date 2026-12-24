#include "drag_content.hpp"
#include <atlas/diagnostics/instrumentation.hpp>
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
        throw std::invalid_argument("generated tree capacity exceeds bounded UI admission");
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
instance::impl::impl(const document& source, const construction& options)
    : tree{tree_limits(source, options), options.memory, options.diagnostics},
      elements{detail::build_tree(tree, source)}, models{detail::make_models(source, options)},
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
        domain->register_service(service);
    }

    const auto counts = binding_counts(source);
    auto producer = detail::animation_producer;
    for (const auto& context : source.models)
    {
        model_order.push_back(context.name);
        const auto& model = models.at(context.name);
        domain->bind_context(context.name, model);
        if (const auto count = counts.find(context.name); count != counts.end())
        {
            bindings.emplace(context.name,
                             std::make_unique<ui_mvvm::binding_session>(
                                 tree, model, ++producer, ui_mvvm::binding_limits{count->second},
                                 options.memory, diagnostics));
        }
    }

    bind_elements(source, options);
    bind_palette(source, options.palette);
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
void instance::impl::bind_properties(const element& node, ui::element_handle target)
{
    for (const auto& property : node.properties)
    {
        auto& binding = *bindings.at(property.model);
        const auto token = binding.bind(target, property.binding);
        properties.emplace(std::pair{target.index, property.binding.target},
                           bound_property{&binding, token});
    }
}

/// @brief Resolve texture references, input policies, model routes, and isolated Lua behaviors.
void instance::impl::bind_elements(const document& source, const construction& options)
{
    std::set<std::string_view> navigation;
    for (const auto& route : options.navigation)
    {
        if (!options.navigate || !elements.contains(route.element))
        {
            throw std::invalid_argument("Flow control does not resolve in its source screen");
        }

        navigation.insert(route.element);
    }

    std::set<assets::asset_id> registered;
    if (options.activate_widget_behavior && source.script)
    {
        detail::register_behavior_source(source.script->script.source, *domain, registered,
                                         options);
        widget_behavior = detail::make_widget_behavior(
            *source.script, *domain,
            [](auto name)
            {
                return std::string{name};
            },
            source.animations);
    }

    detail::material_sources materials{options};
    std::size_t event_count = 0;
    for (const auto& node : source.elements)
    {
        event_count += node.events.size();
    }

    events.reserve(event_count);
    for (const auto& node : source.elements)
    {
        try
        {
            events.insert(events.end(), node.events.begin(), node.events.end());
            const auto target = elements.at(node.id);
            bind_properties(node, target);
            auto texture = node.texture;
            if (node.material)
            {
                const auto& material = materials.resolve(*node.material);
                tree.set_material(target, material.style);
                texture = material.texture;
            }

            if (texture)
            {
                (void)options.storage.describe(*texture);
                textures.emplace(node.id, *texture);
            }

            if (!(node.generation && node.generation->policy.virtualization) &&
                (node.drag_source || node.drop_target || node.accessible || node.focus ||
                 node.interaction || !node.actions.empty() || !node.events.empty() || node.script ||
                 navigation.contains(node.id)))
            {
                const auto event_bindings =
                    std::span<const event_action>{events}.last(node.events.size());
                input.bind(
                    target,
                    detail::make_handler(node, models, domain, registered, options, event_bindings),
                    node.interaction.value_or(ui::interaction_options{}));
            }

            detail::configure_accessibility(input, target, node);
            detail::configure_drag(input, target, node);
        }
        catch (const std::logic_error& error)
        {
            throw std::invalid_argument("UI element " + node.id + ": " + error.what());
        }
    }

    detail::configure_navigation(input, elements, source);
    material_dependencies = std::move(materials.dependencies);
    material_shaders = std::move(materials.shaders);
}

/// @brief Validate all inputs before the candidate can become the active UI.
std::unique_ptr<instance> instance::build(const document& source, const construction& options)
{
    const diagnostics::operation_scope scope{options.diagnostics,
                                             {"ui.content.build", "ui.content"}};
    detail::validate(source);
    if (source.item_context)
    {
        throw std::invalid_argument("widget item context requires generated entry construction");
    }

    if (options.reads.cancellation.stop_requested())
    {
        throw jobs::job_cancelled{};
    }

    auto state = std::make_unique<impl>(source, options);
    if (options.reads.cancellation.stop_requested())
    {
        throw jobs::job_cancelled{};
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

        result->register_animation(animation.id, animation.clip);
        if (!animation.trigger_model.empty())
        {
            if (options.activate_widget_behavior)
            {
                result->bind_animation_action({animation.trigger_model, animation.trigger_action},
                                              animation.clip);
            }
            else
            {
                (void)result->model(animation.trigger_model)
                    .description()
                    .action(animation.trigger_action);
            }
        }
    }

    return result;
}
} // namespace atlas::ui_content
