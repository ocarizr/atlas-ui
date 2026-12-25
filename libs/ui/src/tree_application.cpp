/** @file @brief Validate complete packets before nonallocating requested-state publication. */
#include "boundary_validation.hpp"
#include "canvas_validation.hpp"
#include "tree_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
namespace
{
/// @brief Decode only validated width/height commands; zero and automatic are distinct.
std::pair<float, bool> extent_value(const property_value& value)
{
    return std::holds_alternative<std::monostate>(value) ? std::pair{0.f, false}
                                                         : std::pair{std::get<float>(value), true};
}

/// @brief Identify the authored canvas fields that must validate together.
bool canvas_field(property field)
{
    return field >= property::canvas_x_offset_min && field <= property::canvas_y_anchor_max;
}

/// @brief Select one scalar from a staged canvas slot.
float* canvas_value(canvas_slot& slot, property field)
{
    switch (field)
    {
        case property::canvas_x_offset_min:
            return &slot.horizontal.offset_min;
        case property::canvas_x_offset_max:
            return &slot.horizontal.offset_max;
        case property::canvas_y_offset_min:
            return &slot.vertical.offset_min;
        case property::canvas_y_offset_max:
            return &slot.vertical.offset_max;
        case property::canvas_x_anchor_min:
            return &slot.horizontal.anchor_min;
        case property::canvas_x_anchor_max:
            return &slot.horizontal.anchor_max;
        case property::canvas_y_anchor_min:
            return &slot.vertical.anchor_min;
        case property::canvas_y_anchor_max:
            return &slot.vertical.anchor_max;
        default:
            return nullptr;
    }
}

/// @brief Compare and update one validated absolute value.
bool assign(float& destination, float value)
{
    if (destination == value)
    {
        return false;
    }

    destination = value;
    return true;
}

/// @brief Material assignment is independent from requested scalar/layout state.
void apply_material(entt::registry& registry, entt::entity target, const property_write& write,
                    invalidation& dirty)
{
    auto& style = registry.get<paint_style>(target);
    if (style.material &&
        assign(*try_material_value(*style.material, write.field), std::get<float>(write.value)))
    {
        dirty.paint = true;
    }
}

/// @brief Scroll commands use the same staged validation as ordinary scalar properties.
float* scroll_value(panel_layout& panel, property field)
{
    auto* scroll = std::get_if<scroll_layout>(&panel);
    if (!scroll)
    {
        return nullptr;
    }

    return field == property::scroll_x ? &scroll->offset.x : &scroll->offset.y;
}

/// @brief Select an edge in declaration order for the contiguous inset command ranges.
float& edge(layout_insets& values, property field, property first)
{
    const std::array edges{&layout_insets::left, &layout_insets::top, &layout_insets::right,
                           &layout_insets::bottom};
    return values.*edges[static_cast<unsigned>(field) - static_cast<unsigned>(first)];
}

/// @brief A stack spacing command is valid for either stack orientation.
float* spacing(panel_layout& panel)
{
    if (auto* horizontal = std::get_if<horizontal_layout>(&panel))
    {
        return &horizontal->spacing;
    }

    if (auto* vertical = std::get_if<vertical_layout>(&panel))
    {
        return &vertical->spacing;
    }

    return nullptr;
}
} // namespace

/// @brief Resolve target domains and validate final slot values as a group.
frame_status element_tree::impl::prepare_writes(std::span<const property_write> writes,
                                                std::optional<canvas_writes>& canvas,
                                                bool& geometry_changed)
{
    geometry_changed = false;

    for (const auto& write : writes)
    {
        if (!live(write.target))
        {
            return {frame_errc::invalid_request};
        }

        const auto index = write.target.index;
        auto& target_node = at(index);
        const auto& current = target_node.requested;
        if (paint_color_slot(write.field) && !registry.all_of<paint_style>(slots[index].entity))
        {
            return {frame_errc::invalid_request};
        }

        if (material_slot(write.field))
        {
            const auto* style = registry.try_get<paint_style>(slots[index].entity);
            if (!style || !style->material ||
                !valid_material_slot(style->material->kind, write.field,
                                     std::get<float>(write.value)))
            {
                return {frame_errc::invalid_request};
            }

            continue;
        }

        if (write.field == property::width || write.field == property::height)
        {
            const auto [value, fixed] = extent_value(write.value);
            geometry_changed = geometry_changed ||
                               (write.field == property::width
                                    ? current.width != value || current.width_fixed != fixed
                                    : current.height != value || current.height_fixed != fixed);
        }
        else if (write.field >= property::margin_left && write.field <= property::margin_bottom)
        {
            geometry_changed |= edge(target_node.layout.margin, write.field,
                                     property::margin_left) != std::get<float>(write.value);
        }
        else if (write.field >= property::padding_left && write.field <= property::padding_bottom)
        {
            geometry_changed |= edge(target_node.layout.padding, write.field,
                                     property::padding_left) != std::get<float>(write.value);
        }
        else if (write.field == property::spacing || write.field == property::scroll_x ||
                 write.field == property::scroll_y)
        {
            const auto* value = write.field == property::spacing
                                    ? spacing(target_node.panel)
                                    : scroll_value(target_node.panel, write.field);
            if (!value)
            {
                return {frame_errc::invalid_request};
            }

            geometry_changed |= *value != std::get<float>(write.value);
        }
        else if (canvas_field(write.field))
        {
            if (!canvas)
            {
                if (!detail::preparation_limit::admit(memory.get()))
                {
                    return {frame_errc::storage_exhausted};
                }

                canvas.emplace(memory.get());
            }

            const auto entry = canvas->try_emplace(index, child_slot(index)).first;
            auto* destination = canvas_value(entry->second, write.field);
            if (!destination)
            {
                return {frame_errc::invalid_request};
            }

            *destination = std::get<float>(write.value);
        }
    }

    if (canvas)
    {
        if (const auto status = validate_canvas(*canvas); !status)
        {
            return status;
        }

        geometry_changed |= !canvas->empty();
    }

    return {};
}

/// @brief Validate coupled slot constraints after applying the entire batch.
frame_status element_tree::impl::validate_canvas(canvas_writes& canvas)
{
    for (auto entry = canvas.begin(); entry != canvas.end();)
    {
        const auto& [index, slot] = *entry;
        const auto parent = at(index).parent;
        const auto* panel =
            parent == none ? nullptr : std::get_if<canvas_layout>(&at(parent).panel);
        if (!panel || !detail::validate_slot(slot, *panel) ||
            !detail::validate_boundary_values(child_boundaries(index), slot))
        {
            return {frame_errc::invalid_request};
        }

        if (child_slot(index) == slot)
        {
            entry = canvas.erase(entry);
        }
        else
        {
            ++entry;
        }
    }

    return {};
}

/// @brief Allocate missing slots before committing any layout state.
void element_tree::impl::apply_canvas(const canvas_writes& canvas)
{
    // Every owner-side validation and storage admission has already succeeded.
    for (const auto& [index, slot] : canvas)
    {
        const auto entity = slots[index].entity;
        if (slot == canvas_slot{})
        {
            registry.remove<canvas_slot>(entity);
        }
        else
        {
            registry.emplace_or_replace<canvas_slot>(entity, slot);
        }

        subtree(index, true);
        ancestors(at(index).parent);
    }
}

/// @brief Commit scalar values using the ordinary tree invalidation rules.
void element_tree::impl::apply_scalar(const property_write& write)
{
    auto& target_node = at(write.target.index);
    if (write.field == property::scroll_x || write.field == property::scroll_y)
    {
        if (assign(*scroll_value(target_node.panel, write.field), std::get<float>(write.value)))
        {
            subtree(write.target.index, true);
            ancestors(target_node.parent);
        }

        return;
    }

    if (material_slot(write.field))
    {
        apply_material(registry, slots[write.target.index].entity, write, target_node.dirty);

        return;
    }

    auto& value = target_node.requested;
    bool changed = false;
    bool layout = false;
    switch (write.field)
    {
        case property::width:
        {
            const auto [extent, fixed] = extent_value(write.value);
            changed = value.width != extent || value.width_fixed != fixed;
            value.width = extent;
            value.width_fixed = fixed;
            layout = true;
            break;
        }
        case property::height:
        {
            const auto [extent, fixed] = extent_value(write.value);
            changed = value.height != extent || value.height_fixed != fixed;
            value.height = extent;
            value.height_fixed = fixed;
            layout = true;
            break;
        }
        case property::opacity:
            changed = value.opacity != std::get<float>(write.value);
            value.opacity = std::get<float>(write.value);
            break;
        case property::visible:
            changed = value.visible != std::get<bool>(write.value);
            value.visible = std::get<bool>(write.value);
            break;
        case property::translate_x:
            changed = assign(target_node.translation.x, std::get<float>(write.value));
            break;
        case property::translate_y:
            changed = assign(target_node.translation.y, std::get<float>(write.value));
            break;
        case property::scale_x:
            changed = assign(target_node.scale.x, std::get<float>(write.value));
            break;
        case property::scale_y:
            changed = assign(target_node.scale.y, std::get<float>(write.value));
            break;
        case property::rotate:
            changed = assign(target_node.rotation, std::get<float>(write.value));
            break;
        case property::margin_left:
        case property::margin_top:
        case property::margin_right:
        case property::margin_bottom:
            changed = assign(edge(target_node.layout.margin, write.field, property::margin_left),
                             std::get<float>(write.value));
            layout = true;
            break;
        case property::padding_left:
        case property::padding_top:
        case property::padding_right:
        case property::padding_bottom:
            changed = assign(edge(target_node.layout.padding, write.field, property::padding_left),
                             std::get<float>(write.value));
            layout = true;
            break;
        case property::spacing:
            changed = assign(*spacing(target_node.panel), std::get<float>(write.value));
            layout = true;
            break;
        default:
            break; // Canvas fields were committed as a group.
    }

    if (changed)
    {
        subtree(write.target.index, layout);
        if (layout)
        {
            ancestors(target_node.parent);
        }
    }
}

/// @brief Immutable packets originate from the sole bound producer; validate freshness atomically.
frame_status element_tree::apply(const command_batch& batch)
{
    if (const auto status = access(); !status)
    {
        return status;
    }

    if (!batch.status())
    {
        return batch.status();
    }

    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.tree.apply", "ui.cpu"}};
    if (batch.session() != impl_->session || batch.frame() < impl_->frame || batch.frame() == 0 ||
        (batch.frame() == impl_->frame ? batch.ordinal() != impl_->ordinal + 1
                                       : batch.ordinal() != 1))
    {
        scope.fail();
        return {frame_errc::invalid_request};
    }

    std::optional<impl::canvas_writes> canvas;
    bool geometry_changed = false;
    if (const auto status = impl_->prepare_writes(batch.writes(), canvas, geometry_changed);
        !status)
    {
        scope.fail();
        return status;
    }

    if (geometry_changed)
    {
        if (!impl_->ensure_layout_revision())
        {
            scope.fail();
            return {frame_errc::capacity_exceeded};
        }
    }

    if (canvas && !canvas->empty())
    {
        impl_->apply_canvas(*canvas);
    }

    for (const auto& write : batch.writes())
    {
        if (write.field == property::text)
        {
            auto& caption = impl_->at(write.target.index).text;
            const auto& text = std::get<std::shared_ptr<const std::string>>(write.value);
            if (caption ? *caption != *text : !text->empty())
            {
                caption = text;
                impl_->subtree(write.target.index, false);
            }
        }
        else if (paint_color_slot(write.field))
        {
            auto& paint = impl_->registry.get<paint_style>(impl_->slots[write.target.index].entity);
            const auto channel =
                static_cast<unsigned>(write.field) - static_cast<unsigned>(property::paint_red);
            impl_->at(write.target.index).dirty.paint |=
                assign(paint.color[channel], std::get<float>(write.value));
        }
        else
        {
            impl_->apply_scalar(write);
        }
    }

    impl_->frame = batch.frame();
    impl_->ordinal = batch.ordinal();
    if (geometry_changed)
    {
        ++impl_->layout_revision;
    }

    return {};
}
} // namespace atlas::ui
