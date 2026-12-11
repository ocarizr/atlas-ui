/** @file @brief AUIP generation extension preserves native item contracts without XML conversion.
 */
#pragma once
#include "prepared_material_fields.hpp"
#include <atlas/mvvm_content/detail/prepared_definition.hpp>

namespace atlas::ui_content::detail
{
/// @brief Encode direct placements separately so legacy widget records stay byte-compatible.
template <class Archive> void prepared_widget_instances(Archive& format, document& source)
{
    for (auto& node : source.elements)
    {
        format.optional(node.widget,
                        [](auto& archive, assets::asset_ref& widget)
                        {
                            reference(archive, widget);
                        });
    }
}

/// @brief Encode capacity through a fixed-width count independent of native size_t.
template <class Archive>
void prepared_generation_policy(Archive& archive, generation_definition& source)
{
    archive.fields(source.entry_template, source.model, source.collection);
    archive.choice(source.policy.capacity, generation_capacity::fixed);
    auto count = static_cast<std::uint32_t>(source.policy.count);
    archive.field(count);
    if constexpr (Archive::reading)
    {
        source.policy.count = count;
    }

    archive.choice(source.policy.empty, empty_cell_policy::explicit_cells);
}

/// @brief Keep generation metadata separate from the backwards-compatible base element encoding.
template <class Archive> void prepared_generation_fields(Archive& format, document& source)
{
    format.sequence(source.entry_templates, 64,
                    [](auto& archive, entry_template_reference& entry)
                    {
                        archive.field(entry.name);
                        reference(archive, entry.source);
                    });
    format.optional(source.item_context,
                    [](auto& archive, item_context_definition& context)
                    {
                        archive.field(context.name);
                        archive.sequence(context.fields, 4096,
                                         [](auto& fields, mvvm::parameter_definition& field)
                                         {
                                             fields.field(field.name);
                                             fields.choice(field.type, mvvm::value_type::text);
                                         });
                    });
    for (auto& node : source.elements)
    {
        format.optional(node.generation,
                        [](auto& archive, generation_definition& generation)
                        {
                            prepared_generation_policy(archive, generation);
                        });
        format.sequence(node.item_properties, 4,
                        [](auto& archive, item_property_binding& property)
                        {
                            archive.fields(property.context, property.binding.source,
                                           property.presence);
                            archive.choice(property.binding.target, ui::property::visible);
                            archive.choice(property.binding.mode, ui_mvvm::binding_mode::two_way);
                            mvvm_content::detail::prepared_scalar(archive, property.absent);
                        });
    }
}

/// @brief Append v14 extent policies without changing any v13 generation or widget record.
template <class Archive> void prepared_virtualization_fields(Archive& format, document& source)
{
    for (auto& node : source.elements)
    {
        if (!node.generation)
        {
            continue;
        }

        format.optional(node.generation->policy.virtualization,
                        [](auto& archive, generation_virtualization& options)
                        {
                            archive.fields(options.height, options.height_field,
                                           options.empty_height);
                            auto overscan = static_cast<std::uint32_t>(options.overscan);
                            archive.field(overscan);
                            if constexpr (Archive::reading)
                            {
                                options.overscan = overscan;
                            }
                        });
    }
}
} // namespace atlas::ui_content::detail
