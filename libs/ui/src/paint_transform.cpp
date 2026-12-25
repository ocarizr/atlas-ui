/** @file @brief Affine operations preserve a short translation path and checked output. */
#include "paint_transform.hpp"
#include "layout_validation.hpp"
#include <algorithm>
#include <atlas/ui/root_presentation.hpp>
#include <cmath>
#include <numbers>

namespace atlas::ui::detail
{
namespace
{
/// @brief Invert viewport coordinates directly into the original border-local space.
std::pair<double, double> inverse(const paint_transform& map, layout_rect border,
                                  layout_point point)
{
    if (map.translation_only())
    {
        const auto origin_x = static_cast<float>(border.x + map.x);
        const auto origin_y = static_cast<float>(border.y + map.y);
        return {static_cast<double>(point.x) - origin_x, static_cast<double>(point.y) - origin_y};
    }

    const auto determinant = map.xx * map.yy - map.xy * map.yx;
    const auto dx = point.x - map.x;
    const auto dy = point.y - map.y;
    return {(map.yy * dx - map.xy * dy) / determinant - border.x,
            (map.xx * dy - map.yx * dx) / determinant - border.y};
}

/// @brief Exact right angles retain rectangular masks and stable edge coordinates.
std::pair<double, double> direction(float degrees)
{
    const auto angle = std::remainder(static_cast<double>(degrees), 360.);
    if (angle == 0)
    {
        return {1, 0};
    }

    if (angle == 90)
    {
        return {0, 1};
    }

    if (angle == -90)
    {
        return {0, -1};
    }

    if (std::abs(angle) == 180)
    {
        return {-1, 0};
    }

    const auto radians = angle * std::numbers::pi / 180.;
    return {std::cos(radians), std::sin(radians)};
}
} // namespace

/// @brief A scissor can represent axes that are preserved or exactly exchanged.
bool paint_transform::axes_preserved() const noexcept
{
    return (xy == 0 && yx == 0) || (xx == 0 && yy == 0);
}

/// @brief Recognize the common path with no rotation or scale.
bool paint_transform::translation_only() const noexcept
{
    return xx == 1 && yy == 1 && xy == 0 && yx == 0;
}

/// @brief Reject nonfinite or unrepresentable coordinates before publishing a packet.
layout_point paint_transform::project(layout_point point) const
{
    geometry_check check;
    return project(point, check);
}

/// @brief Validate every corner before scheduling any tessellation.
layout_point paint_transform::project(layout_point point, geometry_check& check) const
{
    return {check.narrow(xx * point.x + xy * point.y + x),
            check.narrow(yx * point.x + yy * point.y + y)};
}

/// @brief Preserve dimensions for translation-only geometry, including large logical coordinates.
layout_rect paint_transform::bounds(layout_rect border, geometry_check& check) const
{
    if (translation_only())
    {
        const auto at = project({border.x, border.y}, check);
        return {at.x, at.y, border.width, border.height};
    }

    const auto end_x = check.narrow(static_cast<double>(border.x) + border.width);
    const auto end_y = check.narrow(static_cast<double>(border.y) + border.height);
    const auto a = project({border.x, border.y}, check);
    const auto b = project({end_x, border.y}, check);
    const auto c = project({border.x, end_y}, check);
    const auto d = project({end_x, end_y}, check);
    const auto [left, right] = std::minmax({a.x, b.x, c.x, d.x});
    const auto [top, bottom] = std::minmax({a.y, b.y, c.y, d.y});
    return {left, top, check.narrow(static_cast<double>(right) - left),
            check.narrow(static_cast<double>(bottom) - top)};
}

/// @brief A collapsed transform has no meaningful local coordinates.
bool paint_transform::invertible() const noexcept
{
    const auto determinant = xx * yy - xy * yx;
    return std::isfinite(determinant) && determinant != 0;
}

/// @brief A retained capture on a collapsed border receives a neutral local position.
std::optional<layout_point> paint_transform::try_local(layout_rect border, layout_point point) const
{
    if (!invertible())
    {
        return layout_point{};
    }

    const auto [local_x, local_y] = inverse(*this, border, point);
    geometry_check check;
    const layout_point value{check.narrow(local_x), check.narrow(local_y)};
    if (!check.status())
    {
        return std::nullopt;
    }

    return value;
}

/// @brief Collapsed geometry maps to a neutral local position.
layout_point paint_transform::local(layout_rect border, layout_point point) const
{
    return try_local(border, point).value_or(layout_point{});
}

/// @brief Test the true border in local space even when its viewport hull is much larger.
bool paint_transform::hit(layout_rect border, layout_point point) const noexcept
{
    if (!invertible())
    {
        return false;
    }

    const auto [local_x, local_y] = inverse(*this, border, point);
    return local_x >= 0 && local_y >= 0 && local_x < border.width && local_y < border.height;
}

/// @brief Compose around the original layout pivot without changing layout inputs.
paint_transform compose(const paint_transform& parent, layout_rect border,
                        const element_record& node, geometry_check& check)
{
    const auto& style = node.paint;
    if (style.scale == layout_point{1, 1} && style.rotation == 0)
    {
        auto result = parent;
        if (parent.translation_only())
        {
            result.x = check.narrow(parent.x + style.translation.x);
            result.y = check.narrow(parent.y + style.translation.y);
        }
        else
        {
            result.x += parent.xx * style.translation.x + parent.xy * style.translation.y;
            result.y += parent.yx * style.translation.x + parent.yy * style.translation.y;
        }

        return result;
    }

    const auto pivot = resolve_transform_origin(border, node.visual);
    const auto [cosine, sine] = direction(style.rotation);
    const auto xx = cosine * style.scale.x;
    const auto xy = -sine * style.scale.y;
    const auto yx = sine * style.scale.x;
    const auto yy = cosine * style.scale.y;
    const auto x = static_cast<double>(style.translation.x) + pivot.x - xx * pivot.x - xy * pivot.y;
    const auto y = static_cast<double>(style.translation.y) + pivot.y - yx * pivot.x - yy * pivot.y;
    return {parent.xx * xx + parent.xy * yx,          parent.xx * xy + parent.xy * yy,
            parent.yx * xx + parent.yy * yx,          parent.yx * xy + parent.yy * yy,
            parent.xx * x + parent.xy * y + parent.x, parent.yx * x + parent.yy * y + parent.y};
}
} // namespace atlas::ui::detail

namespace atlas::ui
{
namespace
{
/// @brief Reject stale/foreign geometry and nonroot elements before visual-coordinate mapping.
std::pair<const element_record*, layout_rect>
root_border(const element_snapshot& source, const layout_snapshot& geometry, element_handle root)
{
    if (source.session() != geometry.session() || source.revision() != geometry.revision() ||
        source.viewport() != geometry.viewport())
    {
        return {};
    }

    const auto node = std::ranges::find(source.elements(), root, &element_record::target);
    const auto bounds = geometry.find(root);
    if (node == source.elements().end() || node->parent.generation || !bounds)
    {
        return {};
    }

    return {&*node, bounds->bounds};
}
} // namespace

/// @brief Share exact paint math, including translation, scale, rotation and transform origin.
std::optional<layout_rect> try_root_visual_bounds(const element_snapshot& source,
                                                  const layout_snapshot& geometry,
                                                  element_handle root)
{
    const auto [node, border] = root_border(source, geometry, root);
    if (!node)
    {
        return std::nullopt;
    }

    detail::geometry_check check;
    const auto bounds = detail::compose({}, border, *node, check).bounds(border, check);
    if (!check.status() || !detail::validate_viewport(bounds))
    {
        return std::nullopt;
    }

    return bounds;
}

/// @brief Screen-space placement falls back to an empty rectangle on refusal.
layout_rect root_visual_bounds(const element_snapshot& source, const layout_snapshot& geometry,
                               element_handle root)
{
    return try_root_visual_bounds(source, geometry, root).value_or(layout_rect{});
}

/// @brief Use inverse visual mapping instead of an axis-aligned approximation for popup admission.
bool root_visual_contains(const element_snapshot& source, const layout_snapshot& geometry,
                          element_handle root, layout_point point)
{
    if (!std::isfinite(point.x) || !std::isfinite(point.y))
    {
        return {};
    }

    const auto [node, border] = root_border(source, geometry, root);
    if (!node)
    {
        return false;
    }

    detail::geometry_check check;
    const auto transform = detail::compose({}, border, *node, check);
    return check.status() && transform.hit(border, point);
}
} // namespace atlas::ui
