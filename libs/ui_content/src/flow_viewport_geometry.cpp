/** @file @brief Mapped submenu layout size is independent from inherited host clipping. */
#include "flow_viewport_state.hpp"
#include <algorithm>
#include <atlas/ui/root_presentation.hpp>

namespace atlas::ui_content
{
namespace
{
/// @brief Map inherited translations without silently reflowing scaled or rotated hosts.
std::optional<ui::layout_rect> translated(instance& view, const ui::layout_snapshot& geometry,
                                          ui::element_handle node)
{
    const auto item = geometry.find(node);
    if (!item)
    {
        return std::nullopt;
    }

    auto result = item->bounds;
    for (auto ancestor = node; ancestor.generation; ancestor = view.tree().parent(ancestor))
    {
        const auto style = view.tree().paint(ancestor);
        if (style.scale != ui::layout_point{1, 1} || style.rotation != 0)
        {
            return std::nullopt;
        }

        result.x += style.translation.x;
        result.y += style.translation.y;
    }

    return result;
}
} // namespace

/// @brief Arrange at the full host size; clip paint/input without shrinking the child's layout.
bool flow_viewport::impl::arrange(ui::layout_rect bounds)
{
    const auto shown = flow.presentation(); // Checks affinity before touching coordinator state.
    layers.clear();
    for (auto item : shown)
    {
        auto area = bounds;
        auto clip = bounds;
        float opacity = 1;
        if (item.parent && !item.host.empty())
        {
            const auto parent = std::ranges::find_if(layers,
                                                     [&](const auto& value)
                                                     {
                                                         return value.item.view == item.parent;
                                                     });
            if (parent == layers.end())
            {
                return false;
            }

            const auto host = item.parent->find(item.host);
            const auto mapped = translated(*item.parent, parent->geometry, host);
            if (!mapped)
            {
                return false;
            }

            area = *mapped;
            clip = ui::intersect_clip(parent->bounds, area);
            opacity = parent->opacity;
            for (auto node = host; node.generation; node = item.parent->tree().parent(node))
            {
                const auto requested = item.parent->tree().requested(node);
                if (!requested.visible)
                {
                    clip.width = 0;
                }

                opacity *= requested.opacity;
                if (item.parent->tree().paint(node).clip)
                {
                    const auto parent_clip = translated(*item.parent, parent->geometry, node);
                    if (!parent_clip)
                    {
                        return false;
                    }

                    clip = ui::intersect_clip(clip, *parent_clip);
                }
            }
        }

        item.view->synchronize_generated();
        auto geometry = layout.update(item.view->tree(), area);
        if (!geometry.status())
        {
            return false;
        }

        if (item.view->measure_generated(geometry))
        {
            geometry = layout.update(item.view->tree(), area);
            if (!geometry.status())
            {
                return false;
            }
        }

        auto source = item.view->tree().snapshot();
        auto hit = clip;
        if (item.popup)
        {
            const auto nodes = source.elements();
            if (!nodes.empty())
            {
                hit = ui::intersect_clip(
                    clip, ui::root_visual_bounds(source, geometry, nodes.front().target));
            }
        }

        item.input = item.input && clip.width > 0 && clip.height > 0 && !source.elements().empty();
        layers.push_back({item, std::move(source), std::move(geometry), hit, opacity});
    }

    return true;
}
} // namespace atlas::ui_content
