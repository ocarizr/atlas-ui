/** @file @brief Shared XML/native validation of scoped generation and item presentation contracts.
 */
#include "generation_xml.hpp"
#include <atlas/ui_mvvm/item_binding.hpp>
#include <cmath>
#include <set>

namespace atlas::ui_content::detail
{
/// @brief Deduplicate widget assets used through both direct placements and collection aliases.
std::set<assets::asset_ref> widget_sources(const document& source)
{
    std::set<assets::asset_ref> result;
    for (const auto& entry : source.entry_templates)
    {
        result.insert(entry.source);
    }

    for (const auto& node : source.elements)
    {
        if (node.widget)
        {
            result.insert(*node.widget);
        }
    }

    return result;
}

/// @brief Identify documents needing the direct-widget encoding extension.
bool has_widget_instances(const document& source)
{
    return std::ranges::any_of(source.elements,
                               [](const auto& node)
                               {
                                   return node.widget.has_value();
                               });
}

namespace
{
/// @brief A placement owns no source-local children and cannot nest inside a widget definition.
bool validate_widget_instance(const document& source, const element& node)
{
    if (!node.widget)
    {
        return true;
    }

    if (node.widget->type != assets::asset_type::widget || node.generation ||
        !std::holds_alternative<ui::overlay_layout>(node.panel) ||
        source.presentation.type == assets::asset_type::widget ||
        std::ranges::find(source.elements, node.id, &element::parent) != source.elements.end())
    {
        return false;
    }

    if (!assets::try_format_id(node.widget->id).has_value())
    {
        return false;
    }

    return true;
}

/// @brief Local generation names follow the same bounded ASCII vocabulary as authored IDs.
bool generation_name(std::string_view name)
{
    return !name.empty() && name.size() <= 64 &&
           std::ranges::all_of(name,
                               [](char value)
                               {
                                   return (value >= 'a' && value <= 'z') ||
                                          (value >= 'A' && value <= 'Z') ||
                                          (value >= '0' && value <= '9') || value == '_' ||
                                          value == '-';
                               });
}

/// @brief A temporary immutable schema reuses the binding adapter's exact type/domain rules.
std::optional<mvvm::schema> item_schema(const item_context_definition& context)
{
    mvvm::definition source{"widget_item", {}, {}, {}, {{"items", {}, {}}}};
    if (!generation_name(context.name) || context.fields.size() > 4096)
    {
        return {};
    }

    for (const auto& field : context.fields)
    {
        mvvm::value initial;
        switch (field.type)
        {
            case mvvm::value_type::boolean:
                initial = false;
                break;
            case mvvm::value_type::integer:
                initial = std::int64_t{0};
                break;
            case mvvm::value_type::number:
                initial = 0.0;
                break;
            case mvvm::value_type::text:
                initial = std::string{};
                break;
            default:
                return {};
        }

        if (!generation_name(field.name))
        {
            return {};
        }

        source.collections[0].fields.push_back({field.name, std::move(initial)});
    }

    auto result = mvvm::try_compile(source);
    if (!result.has_value())
    {
        return {};
    }

    return std::move(*result.value_if());
}

/// @brief Item and scalar bindings cannot own the same destination property.
bool validate_item_properties(const element& node, const document& source,
                              const std::optional<mvvm::schema>& schema)
{
    if (node.item_properties.size() > 4)
    {
        return false;
    }

    std::set<ui::property> targets;
    for (const auto& scalar : node.properties)
    {
        targets.insert(scalar.binding.target);
    }

    for (const auto& property : node.item_properties)
    {
        const auto& binding = property.binding;
        if (!schema || !source.item_context || property.context != source.item_context->name ||
            binding.target > ui::property::visible || !targets.insert(binding.target).second)
        {
            return false;
        }

        if (property.presence)
        {
            if (binding.target != ui::property::visible ||
                binding.mode != ui_mvvm::binding_mode::one_way || !binding.source.empty() ||
                property.absent != mvvm::value{false})
            {
                return false;
            }
        }
        else
        {
            const ui_mvvm::item_binding compiled{*schema, schema->collection("items"), binding,
                                                 property.absent};
            if (!compiled.valid())
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Virtualized hosts require a vertical scroll container and a deterministic height policy.
bool valid_virtual_host(const element& node)
{
    if (!node.generation)
    {
        return true;
    }

    const auto& policy = node.generation->policy;
    if (policy.virtualization)
    {
        const auto& options = *policy.virtualization;
        const auto* scroll = std::get_if<ui::scroll_layout>(&node.panel);
        if (!scroll || !scroll->vertical || scroll->horizontal || !std::isfinite(options.height) ||
            options.height < 0 || !std::isfinite(options.empty_height) ||
            options.empty_height < 0 || (options.height > 0) == !options.height_field.empty() ||
            (!options.height_field.empty() && !generation_name(options.height_field)) ||
            options.overscan > 2048 ||
            (policy.empty == empty_cell_policy::explicit_cells && options.height == 0 &&
             options.empty_height <= 0) ||
            node.interaction || node.script || node.focus || node.drag_source || node.drop_target ||
            !node.actions.empty() || !node.events.empty())
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Every boundary uses the same scoped identities, capacity and ownership validation.
bool validate_generation(const document& source)
{
    if (source.entry_templates.size() > 64 || widget_sources(source).size() > 64)
    {
        return false;
    }

    std::set<std::string_view> templates;
    for (const auto& entry : source.entry_templates)
    {
        if (!generation_name(entry.name) || entry.source.type != assets::asset_type::widget ||
            !templates.insert(entry.name).second)
        {
            return false;
        }

        if (!assets::try_format_id(entry.source.id).has_value())
        {
            return false;
        }
    }

    std::optional<mvvm::schema> schema;
    if (source.item_context)
    {
        if (source.presentation.type != assets::asset_type::widget)
        {
            return false;
        }

        schema = item_schema(*source.item_context);
        if (!schema)
        {
            return false;
        }
    }

    for (const auto& node : source.elements)
    {
        if (!validate_widget_instance(source, node))
        {
            return false;
        }

        if (!validate_item_properties(node, source, schema))
        {
            return false;
        }

        if (!node.generation)
        {
            continue;
        }

        const auto& generation = *node.generation;
        const auto model = std::ranges::find(source.models, generation.model, &model_context::name);
        const auto& policy = generation.policy;
        if (source.presentation.type == assets::asset_type::widget ||
            !templates.contains(generation.entry_template) || model == source.models.end() ||
            !generation_name(generation.collection) ||
            policy.capacity > generation_capacity::fixed ||
            policy.empty > empty_cell_policy::explicit_cells ||
            policy.count > (policy.virtualization ? 65536U : 4096U) ||
            (policy.capacity == generation_capacity::dynamic &&
             (policy.count || policy.empty != empty_cell_policy::available)) ||
            (!policy.virtualization && !std::holds_alternative<ui::vertical_layout>(node.panel) &&
             !std::holds_alternative<ui::horizontal_layout>(node.panel) &&
             !std::holds_alternative<ui::grid_layout>(node.panel)) ||
            std::ranges::any_of(source.elements,
                                [&node](const auto& child)
                                {
                                    return child.parent == node.id;
                                }))
        {
            return false;
        }

        if (!valid_virtual_host(node))
        {
            return false;
        }
    }

    if (source.presentation.type == assets::asset_type::widget && !source.entry_templates.empty())
    {
        return false;
    }

    return true;
}
} // namespace atlas::ui_content::detail
