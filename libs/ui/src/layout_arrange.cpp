/** @file @brief Top-down slot placement with checked finite output and stable child ordering. */
#include "layout_flow.hpp"
#include "layout_grid.hpp"
#include "layout_numeric.hpp"
#include "layout_stack.hpp"
#include "layout_state.hpp"
#include <algorithm>

namespace atlas::ui::detail
{
namespace
{
/// @brief One axis is passed as an aggregate to keep origin/extent/bounds roles explicit.
struct axis_input
{
    double origin;              ///< Parent slot origin.
    double extent;              ///< Parent slot extent.
    float before;               ///< Leading outer margin.
    float after;                ///< Trailing outer margin.
    float desired;              ///< Measured border extent.
    float minimum;              ///< Own minimum, which may overflow the slot.
    float maximum;              ///< Own maximum, possibly unbounded.
    bool fixed;                 ///< Explicit requests do not stretch.
    layout_alignment alignment; ///< Position/automatic sizing policy.
};

/// @brief Return position and size, preserving minimum-overflow semantics.
std::pair<float, float> axis(geometry_check& check, axis_input input)
{
    const auto available = std::max(0., input.extent - input.before - input.after);
    const auto natural = input.alignment == layout_alignment::stretch && !input.fixed
                             ? available
                             : std::min(available, static_cast<double>(input.desired));
    const auto size =
        std::clamp(natural, static_cast<double>(input.minimum), static_cast<double>(input.maximum));
    double position = input.origin + input.before;
    if (input.alignment == layout_alignment::center)
    {
        position += (available - size) / 2;
    }

    if (input.alignment == layout_alignment::end)
    {
        position += available - size;
    }

    (void)check.narrow(position + size);
    return {check.narrow(position), check.narrow(size)};
}

/// @brief Margins and own constraints apply uniformly to roots, overlays and stack slots.
layout_rect place(geometry_check& check, const layout_node& node, layout_extent desired,
                  slot_rect slot, flow_policy flow = {})
{
    const auto& style = node.style;
    const auto [x, width] =
        axis(check, {slot.x, slot.width, style.margin.left, style.margin.right, desired.width,
                     style.constraints.minimum.width, style.constraints.maximum.width,
                     flow.horizontal ? false : node.width_fixed,
                     flow.horizontal ? layout_alignment::stretch : style.horizontal});
    const auto [y, height] =
        axis(check, {slot.y, slot.height, style.margin.top, style.margin.bottom, desired.height,
                     style.constraints.minimum.height, style.constraints.maximum.height,
                     flow.vertical ? false : node.height_fixed,
                     flow.vertical ? layout_alignment::stretch : style.vertical});
    return {x, y, width, height};
}

/// @brief Enabled axes preserve natural extent and leading alignment without infinite slots.
layout_rect place_scroll(geometry_check& check, layout_node node, layout_extent desired,
                         slot_rect slot, const scroll_layout& scroll)
{
    const auto margin = node.style.margin;
    if (scroll.horizontal)
    {
        slot.width =
            std::max(slot.width, static_cast<double>(desired.width) + margin.left + margin.right);
        node.style.horizontal = layout_alignment::start;
    }

    if (scroll.vertical)
    {
        slot.height =
            std::max(slot.height, static_cast<double>(desired.height) + margin.top + margin.bottom);
        node.style.vertical = layout_alignment::start;
    }

    return place(check, node, desired, slot);
}

/// @brief Resolve all main-axis sizes before assigning disjoint child slots.
void arrange_children(const arrange_input& input, arranged_branch& result, std::uint32_t index,
                      stack_workspace& scratch, const std::stop_token& stop)
{
    const auto& nodes = input.measured->source->nodes;
    const auto& value = nodes[index];
    const auto border = result.items[index].geometry.bounds;
    const auto padding = value.style.padding;
    const slot_rect content{
        static_cast<double>(border.x) + padding.left, static_cast<double>(border.y) + padding.top,
        std::max(0., static_cast<double>(border.width) - padding.left - padding.right),
        std::max(0., static_cast<double>(border.height) - padding.top - padding.bottom)};
    const auto flow = describe_flow(value.panel);
    const bool canvas = std::holds_alternative<canvas_layout>(value.panel);
    const auto* scroll = std::get_if<scroll_layout>(&value.panel);
    const bool grid = std::holds_alternative<grid_layout>(value.panel);
    if (grid)
    {
        arrange_grid(result, index, content, stop);
    }

    const auto spacing = prepare_stack({*input.measured, result, flow.horizontal, stop}, index,
                                       flow.horizontal ? content.width : content.height, scratch);
    double cursor = spacing.leading;
    for (auto child = value.first; child != no_layout_node; child = nodes[child].next)
    {
        if (stop.stop_requested())
        {
            return;
        }

        auto slot = content;
        if (grid)
        {
            const auto cell = result.items[child].geometry.bounds;
            slot = {cell.x, cell.y, cell.width, cell.height};
        }

        const auto desired = input.measured->desired[child];
        const auto margin = nodes[child].style.margin;
        if (flow.horizontal)
        {
            slot.x += cursor;
            slot.width = static_cast<double>(result.items[child].geometry.bounds.width) +
                         margin.left + margin.right;
            cursor += slot.width + spacing.gap;
        }

        if (flow.vertical)
        {
            slot.y += cursor;
            slot.height = static_cast<double>(result.items[child].geometry.bounds.height) +
                          margin.top + margin.bottom;
            cursor += slot.height + spacing.gap;
        }

        if (canvas)
        {
            place_boundaries(result, child, content);
        }
        else
        {
            result.items[child].geometry.bounds =
                scroll ? place_scroll(result.geometry, nodes[child], desired, slot, *scroll)
                       : place(result.geometry, nodes[child], desired, slot, flow);
        }
    }
}
} // namespace

/// @brief Preorder guarantees that a child's slot is written before its descendants are placed.
arrange_output arrange_layout(const arrange_input& input, const std::stop_token& stop)
{
    auto result = std::make_shared<arranged_branch>(input.measured);
    const auto& nodes = input.measured->source->nodes;
    for (std::size_t index = 0; index < nodes.size(); ++index)
    {
        if (stop.stop_requested())
        {
            return result;
        }

        const auto desired = input.measured->desired[index];
        result->items[index] = {nodes[index].target,
                                {desired, {0, 0, desired.width, desired.height}}};
    }

    if (nodes.empty())
    {
        return result;
    }

    result->items[0].geometry.bounds =
        place(result->geometry, nodes[0], input.measured->desired[0],
              {input.viewport.x, input.viewport.y, input.viewport.width, input.viewport.height});
    stack_workspace scratch{input.measured->source->memory.get()};
    for (std::size_t index = 0; index < nodes.size(); ++index)
    {
        if (stop.stop_requested())
        {
            return result;
        }

        arrange_children(input, *result, static_cast<std::uint32_t>(index), scratch, stop);
    }

    return result;
}

/// @brief Range cells and their newly allocated branch arrays have exclusive worker ownership.
void arrange_roots(const phase_range<arrange_input, arrange_output>& range)
{
    for (std::size_t index = 0; index < range.inputs.size(); ++index)
    {
        if (range.cancelled())
        {
            return;
        }

        range.outputs[index] = arrange_layout(range.inputs[index], range.cancellation);
    }
}
} // namespace atlas::ui::detail
