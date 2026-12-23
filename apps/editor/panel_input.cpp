/** @file @brief Pick painted geometry and route physical input through logical chrome controls. */
#include "panel_scene.hpp"
#include <algorithm>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Check the half-open logical rectangle used by preview painting.
bool contains(ui::layout_rect box, ui::layout_point point)
{
    return point.x >= box.x && point.x < box.x + box.width && point.y >= box.y &&
           point.y < box.y + box.height;
}

/// @brief Pick the transformed triangle using its oriented edges.
bool triangle_contains(ui::layout_point point, std::span<const ui::paint_vertex, 3> vertices)
{
    const auto cross = [point](ui::layout_point a, ui::layout_point b)
    {
        return (b.x - a.x) * (point.y - a.y) - (b.y - a.y) * (point.x - a.x);
    };
    const auto first = cross(vertices[0].position, vertices[1].position);
    const auto second = cross(vertices[1].position, vertices[2].position);
    const auto third = cross(vertices[2].position, vertices[0].position);
    return (first >= 0 && second >= 0 && third >= 0) || (first <= 0 && second <= 0 && third <= 0);
}
} // namespace

/// @brief Check the logical extent of the displayed preview.
bool panel_scene::in_preview(ui::layout_point point) const
{
    return contains(preview_paint_.viewport(), point);
}

/// @brief Return the frontmost painted element covering the point.
ui::element_handle panel_scene::pick_preview(ui::layout_point point) const
{
    const auto quads = preview_paint_.quads();
    for (auto quad = quads.rbegin(); quad != quads.rend(); ++quad)
    {
        if (!contains(quad->clip, point) || !contains(quad->bounds, point))
        {
            continue;
        }

        const std::span vertices{quad->vertices};
        if (triangle_contains(point, vertices.first<3>()) ||
            triangle_contains(point, vertices.last<3>()))
        {
            return quad->target;
        }
    }

    return {};
}

/// @brief Dispatch a batch in order and execute actions only after leaving callbacks.
std::span<const ui::input_event> panel_scene::begin_input(std::span<const input::event> events)
{
    input_bridge_.clear();
    for (auto event : events)
    {
        if (event.device.kind == input::device_kind::pointer)
        {
            event.position.x /= scale_;
            event.position.y /= scale_;
            if (event.kind == input::event_kind::pointer_motion)
            {
                event.value.x /= scale_;
                event.value.y /= scale_;
            }
        }

        input_bridge_.on_input(event);
    }

    ui::validate_input_events(input_bridge_.values());
    input_.begin_frame(++frame_, source_, geometry_);
    input_.process({});
    if (initial_focus_)
    {
        const auto found =
            std::ranges::find_if(focus_targets_,
                                 [&](const auto& item)
                                 {
                                     return item.second.kind == initial_focus_->kind &&
                                            item.second.target == initial_focus_->target;
                                 });
        if (found != focus_targets_.end())
        {
            input_.focus(found->first);
        }

        initial_focus_.reset();
    }

    return input_bridge_.values();
}

/// @brief Rebuilds preserve keyboard intent without reusing a retired runtime identity.
std::optional<control_action> panel_scene::focused_action() const
{
    const auto target = input_.focused();
    const auto found = std::ranges::find(focus_targets_, target,
                                         [](const auto& item)
                                         {
                                             return item.first;
                                         });
    return found == focus_targets_.end() ? std::nullopt : std::optional{found->second};
}

/// @brief Seal only after all window drag callbacks and transactions have returned.
std::vector<control_action> panel_scene::finish_input()
{
    input_.tick();
    input_.late_tick();
    input_.end_frame();
    tree_.apply(tree_.commands().seal());
    return std::exchange(pending_, {});
}

/// @brief Standalone routing remains available for isolated panel tests.
std::vector<control_action> panel_scene::dispatch(std::span<const input::event> events)
{
    const auto packets = begin_input(events);
    input_.process_more(packets);
    return finish_input();
}

/// @brief Borrow the serial owner during root-orchestrated dispatch.
ui::input_session& panel_scene::input() noexcept
{
    return input_;
}

/// @brief Authored tool destinations are intentionally not mistaken for native editor controls.
control_action panel_scene::destination(ui::element_handle target) const
{
    const auto found = std::ranges::find_if(destinations_,
                                            [&](const auto& item)
                                            {
                                                return item.first == target;
                                            });
    return found == destinations_.end() ? control_action{} : found->second;
}
} // namespace atlas::editor
