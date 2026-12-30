/** @file @brief Iterative isolated stacking contexts and inherited rectangular masks. */
#include "layout_validation.hpp"
#include "paint_state.hpp"
#include "preparation_limit.hpp"
#include "snapshot_lookup.hpp"
#include <algorithm>
#include <cmath>

namespace atlas::ui
{
namespace
{
/// @brief Check public rectangle inputs before projecting their trailing edges.
bool valid_rect(layout_rect value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.width) &&
           std::isfinite(value.height) && value.width >= 0 && value.height >= 0;
}

/// @brief Intersect finite rectangles with representable trailing edges.
layout_rect intersection(layout_rect a, layout_rect b) noexcept
{
    const auto x = std::max(a.x, b.x);
    const auto y = std::max(a.y, b.y);
    const auto right =
        std::min(static_cast<double>(a.x) + a.width, static_cast<double>(b.x) + b.width);
    const auto bottom =
        std::min(static_cast<double>(a.y) + a.height, static_cast<double>(b.y) + b.height);
    return layout_rect{x, y, static_cast<float>(std::max(0.0, right - x)),
                       static_cast<float>(std::max(0.0, bottom - y))};
}

} // namespace

/// @brief Empty intersection retains a finite clamped leading position and zero extent.
layout_rect intersect_clip(layout_rect a, layout_rect b)
{
    return try_intersect_clip(a, b).value_or(layout_rect{});
}

/// @brief Check both rectangles before publishing a computed clip to render consumers.
std::optional<layout_rect> try_intersect_clip(layout_rect a, layout_rect b) noexcept
{
    constexpr auto maximum = std::numeric_limits<float>::max();
    if (!valid_rect(a) || !valid_rect(b) || static_cast<double>(a.x) + a.width > maximum ||
        static_cast<double>(a.y) + a.height > maximum ||
        static_cast<double>(b.x) + b.width > maximum ||
        static_cast<double>(b.y) + b.height > maximum)
    {
        return std::nullopt;
    }

    return intersection(a, b);
}

namespace detail
{
namespace
{
/// @brief Apply only masks representable by the shared rectangular clip contract.
layout_rect clip_border(geometry_check& check, layout_rect inherited, layout_rect hull,
                        const paint_transform& transform)
{
    if (!transform.invertible())
    {
        inherited.width = 0;
        return inherited;
    }

    if (!transform.axes_preserved())
    {
        check.failure.store(frame_errc::invalid_request, std::memory_order_relaxed);
        return {};
    }

    return intersect_clip(inherited, hull);
}

/// @brief The owner has already painted; apply its inner clip and offset only to descendants.
void scroll_children(geometry_check& check, paint_transform& transform, layout_rect& clip,
                     const std::optional<scroll_geometry>& scroll)
{
    if (!scroll)
    {
        return;
    }

    clip = clip_border(check, clip, transform.bounds(scroll->viewport, check), transform);
    transform.x -= transform.xx * scroll->offset.x + transform.xy * scroll->offset.y;
    transform.y -= transform.yx * scroll->offset.x + transform.yy * scroll->offset.y;
}

/// @brief A linked viewport's explicit hidden ancestry also hides its independent chrome.
bool scrollbar_owner_visible(const element_snapshot& input, element_handle viewport)
{
    for (std::size_t depth = 0; viewport.generation && depth <= input.elements().size(); ++depth)
    {
        const auto* node = find_element(input, viewport);
        if (!node || !node->requested.visible)
        {
            return false;
        }

        viewport = node->parent;
    }

    return !viewport.generation;
}

/// @brief Fit a visible authored background without coupling traversal to image policy.
void paint_background(paint_preparation& output, const element_record& node, layout_rect bounds,
                      const paint_transform& transform, layout_rect clip, float alpha)
{
    const auto hull = transform.bounds(bounds, output.geometry);
    const auto covered = intersect_clip(clip, hull);
    if (!node.paint.fill || !transform.invertible() || alpha <= 0 || node.paint.color[3] <= 0 ||
        covered.width <= 0 || covered.height <= 0)
    {
        return;
    }

    tessellation_style style{node.paint.color, node.paint.uv, node.paint.texture,
                             node.paint.material};
    style.color[3] *= alpha;
    auto fitted_hull = hull;
    if (node.paint.image)
    {
        const auto fitted = fit_image(bounds, *node.paint.image, style.uv);
        bounds = fitted.bounds;
        style.uv = fitted.uv;
        fitted_hull = transform.bounds(bounds, output.geometry);
    }

    if (bounds.width > 0 && bounds.height > 0)
    {
        output.inputs.push_back({node.target, bounds, fitted_hull, clip, style, transform});
    }
}

/// @brief A thumb is a solid UI primitive in the chrome element's existing stacking context.
void paint_thumb(paint_preparation& output, const scrollbar_geometry& bar,
                 const paint_transform& transform, layout_rect clip, element_handle target,
                 float alpha)
{
    const auto hull = transform.bounds(bar.thumb, output.geometry);
    const auto covered = intersect_clip(clip, hull);
    if (covered.width <= 0 || covered.height <= 0 || alpha <= 0 || bar.color[3] <= 0 ||
        !transform.invertible())
    {
        return;
    }

    tessellation_style style{bar.color};
    style.color[3] *= alpha;
    output.inputs.push_back({target, bar.thumb, hull, clip, style, transform});
}

struct visit
{
    std::size_t index;         ///< Node in captured slot order.
    paint_transform transform; ///< Inherited presentation transform.
    layout_rect clip;          ///< Inherited effective rectangular viewport.
    float alpha;               ///< Ancestor opacity product.
    bool visible;              ///< Ancestor visibility conjunction.
}; ///< Bounded explicit traversal stack, not recursive C++ execution.

/// @brief Reserve every buffer needed for traversal before emitting any region or quad.
frame_status reserve_paint(std::pmr::memory_resource* memory, std::size_t count, std::size_t bars,
                           std::pmr::vector<visit>& stack, paint_preparation& result,
                           std::pmr::vector<presentation_region>* regions, bool emit_quads)
{
    if (!preparation_limit::admit(memory))
    {
        return {frame_errc::storage_exhausted};
    }

    stack.reserve(count);
    if (emit_quads)
    {
        if (!preparation_limit::admit(memory))
        {
            return {frame_errc::storage_exhausted};
        }

        result.inputs.reserve(count + bars);
        result.roots.reserve(count);
    }

    if (regions)
    {
        regions->reserve(count);
    }

    return {};
}

/// @brief Preserve insertion order when popping children from the traversal stack.
void push_children(std::pmr::vector<visit>& stack, const visit& current, const paint_links& links,
                   std::size_t none)
{
    const auto begin = stack.size();
    for (auto child = links.first[current.index]; child != none; child = links.next[child])
    {
        stack.push_back({child, current.transform, current.clip, current.alpha, current.visible});
    }

    std::reverse(stack.begin() + static_cast<std::ptrdiff_t>(begin), stack.end());
}
} // namespace

/// @brief Resolve inherited state iteratively after stable stacking links have been prepared.
frame_status prepare_paint(const element_snapshot& input, const layout_snapshot& geometry,
                           std::pmr::memory_resource* memory, const std::stop_token& stop,
                           paint_preparation& result,
                           std::pmr::vector<presentation_region>* regions, bool emit_quads)
{
    const auto slots = validate_paint_geometry(input, geometry);
    if (!slots)
    {
        return {frame_errc::invalid_request};
    }

    auto& check = result.geometry;
    if (!preparation_limit::admit(memory))
    {
        return {frame_errc::storage_exhausted};
    }

    const auto nodes = input.elements();
    const auto layouts = geometry.items();
    paint_links links{nodes.size(), memory};
    order_paint(nodes, *slots, memory, links);
    const auto& first = links.first;
    const auto& next = links.next;
    const auto none = nodes.size();

    std::pmr::vector<visit> stack(0, memory);
    if (const auto status = reserve_paint(memory, nodes.size(), geometry.scrollbars().size(), stack,
                                          result, regions, emit_quads);
        !status)
    {
        return status;
    }

    for (auto root = first[none]; root != none; root = next[root])
    {
        const auto before = result.inputs.size();
        stack.push_back({root, {}, input.viewport(), 1, true});
        while (!stack.empty())
        {
            if (stop.stop_requested())
            {
                return {frame_errc::cancelled};
            }

            auto current = stack.back();
            stack.pop_back();
            const auto& node = nodes[current.index];
            auto bounds = layouts[current.index].geometry.bounds;
            current.transform = compose(current.transform, bounds, node, check);
            const auto hull = current.transform.bounds(bounds, check);
            if (!check.status() || !validate_viewport(hull))
            {
                return {frame_errc::arithmetic_overflow};
            }

            current.alpha *= node.requested.opacity;
            current.visible = current.visible && node.requested.visible;
            const auto bar = geometry.find_scrollbar(node.target);
            current.visible =
                current.visible &&
                (!bar || (bar->visible && scrollbar_owner_visible(input, bar->viewport)));
            if (node.paint.clip)
            {
                current.clip = clip_border(check, current.clip, hull, current.transform);
            }

            if (regions)
            {
                regions->push_back({node.target, node.parent, hull, current.clip, current.visible,
                                    bounds, current.transform});
            }

            if (emit_quads && current.visible)
            {
                paint_background(result, node, bounds, current.transform, current.clip,
                                 current.alpha);
            }

            if (emit_quads && bar && current.visible)
            {
                paint_thumb(result, *bar, current.transform, current.clip, node.target,
                            current.alpha);
            }

            scroll_children(check, current.transform, current.clip,
                            geometry.find_scroll(node.target));
            if (!check.status())
            {
                return check.status();
            }

            push_children(stack, current, links, none);
        }

        if (result.inputs.size() != before)
        {
            result.roots.push_back(result.inputs.size());
        }
    }

    return check.status();
}
} // namespace detail
} // namespace atlas::ui
