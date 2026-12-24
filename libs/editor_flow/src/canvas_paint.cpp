/** @file @brief Clipped Atlas graph nodes and elbow connections reuse persistent tree storage. */
#include "canvas_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
#include <cmath>

namespace atlas::editor_flow
{
/// @brief Node rectangles and edge segments use the same portable Canvas layout as authored UI.
void canvas::impl::rect(ui::element_handle node, ui::layout_rect area, std::array<float, 4> color,
                        std::int32_t layer)
{
    ui::layout_style style;
    style.constraints.minimum = {area.width, area.height};
    style.constraints.maximum = style.constraints.minimum;
    tree.set_layout(node, style);
    ui::canvas_slot slot;
    slot.horizontal.offset_min = area.x;
    slot.vertical.offset_min = area.y;
    tree.set_canvas_slot(node, slot);
    ui::paint_style appearance;
    appearance.fill = true;
    appearance.layer = layer;
    appearance.color = color;
    tree.set_paint(node, appearance);
}

/// @brief Convert local graph geometry to clipped host coordinates.
ui::layout_rect clipped(ui::layout_rect area, ui::layout_rect viewport)
{
    area.x += viewport.x;
    area.y += viewport.y;
    const auto right = std::min(area.x + area.width, viewport.x + viewport.width);
    const auto bottom = std::min(area.y + area.height, viewport.y + viewport.height);
    area.x = std::max(area.x, viewport.x);
    area.y = std::max(area.y, viewport.y);
    area.width = std::max(0.F, right - area.x);
    area.height = std::max(0.F, bottom - area.y);
    return area;
}

/// @brief Publish text geometry only for visible portions of the graph.
void canvas::impl::label(item_ref item, std::string text, ui::layout_rect area)
{
    area = clipped(area, bounds);
    if (area.width > 0 && area.height > 0)
    {
        labels.push_back({std::move(item), std::move(text), area});
    }
}

/// @brief Reuse clipped Atlas rectangles for graph decorations.
void canvas::impl::draw(std::size_t& used, ui::layout_rect area, const std::array<float, 4>& color,
                        std::int32_t layer)
{
    if (used == edges.size())
    {
        const auto leaf = tree.create(root);
        tree.set_panel(leaf, ui::leaf_layout{});
        edges.push_back(leaf);
    }

    rect(edges[used++], area, color, layer);
}

/// @brief Paint an axis-aligned segment and its expanded hit region.
void canvas::impl::segment(std::size_t& used, point a, point b, const std::array<float, 4>& color,
                           const item_ref& item)
{
    const auto x = static_cast<float>(std::min(a.x, b.x));
    const auto y = static_cast<float>(std::min(a.y, b.y));
    const auto w = static_cast<float>(std::abs(a.x - b.x));
    const auto h = static_cast<float>(std::abs(a.y - b.y));
    draw(used, {x, y, std::max(2.F, w), std::max(2.F, h)}, color, 1);
    if (item.kind != item_kind::none)
    {
        route_areas.push_back({item, clipped({x - 3, y - 3, w + 8, h + 8}, bounds)});
    }
}

/// @brief Lay out each route's wire and its caption on a separate lane.
canvas_hit canvas::impl::route_edge(const ui_content::flow_transition& route, std::size_t lane,
                                    bool active, std::size_t& used)
{
    const item_ref item{item_kind::transition, route.id};
    const auto& color = active ? colors.accent : colors.muted;
    const auto scale = tool.zoom();
    const auto from = tool.to_view(tool.position({item_kind::screen, route.from}));
    const point start{from.x + 144 * scale, from.y + 22 * scale};
    const auto offset = static_cast<double>(lane) * 24;
    point badge{from.x + 72 * scale, from.y + 44 * scale + 29 + offset};
    const point exit{start.x + 18, start.y};
    segment(used, start, exit, color, item);
    if (nodes.contains(route.to))
    {
        const auto to = tool.to_view(tool.position({item_kind::screen, route.to}));
        const point end{to.x, to.y + 22 * scale};
        const point entry{end.x - 14, end.y};
        const auto lane_y =
            std::max(start.y, end.y) + offset + (entry.x <= exit.x ? 36 * scale : 0);
        segment(used, exit, {exit.x, lane_y}, color, item);
        segment(used, {exit.x, lane_y}, {entry.x, lane_y}, color, item);
        segment(used, {entry.x, lane_y}, entry, color, item);
        segment(used, entry, end, color, item);
        badge = {(exit.x + entry.x) / 2, lane_y};
    }
    else
    {
        segment(used, exit, {exit.x, badge.y}, color, item);
        segment(used, {exit.x, badge.y}, badge, color, item);
    }

    const bool guarded =
        route.guard || std::ranges::find(tool.edit().current().conditions, route.id,
                                         &transition_conditions::transition) !=
                           tool.edit().current().conditions.end();
    auto caption = tool.caption(item);
    if (guarded)
    {
        caption.insert(0, "* ");
    }

    if (!route.enabled)
    {
        caption += " [off]";
    }

    const auto box_width = std::clamp(static_cast<float>(caption.size()) * 7 + 14, 54.F, 164.F);
    const ui::layout_rect box{static_cast<float>(badge.x) - box_width / 2,
                              static_cast<float>(badge.y) - 22, box_width, 21};
    draw(used, box, colors.surface, 2);
    draw(used, {box.x, box.y, 3, box.height}, color, 3);
    label(item, std::move(caption), {box.x + 5, box.y, box.width - 9, box.height});
    return {item, clipped(box, bounds)};
}

/// @brief Compose route lanes, drag feedback and node socket accents.
void canvas::impl::connections()
{
    std::size_t used = 0;
    route_areas.clear();
    const auto selected = tool.selection();
    const auto& graph = tool.edit().current().graph;
    std::map<std::pair<std::string_view, std::string_view>, std::size_t> lanes;
    std::vector<canvas_hit> chips;
    for (const auto& route : graph.transitions)
    {
        if (!nodes.contains(route.from))
        {
            continue;
        }

        const item_ref item{item_kind::transition, route.id};
        const bool active = std::ranges::find(selected, item) != selected.end();
        chips.push_back(route_edge(route, lanes[{route.from, route.to}]++, active, used));
    }

    route_areas.insert(route_areas.end(), chips.begin(), chips.end());
    if (!connecting.empty() && nodes.contains(connecting))
    {
        const auto scale = tool.zoom();
        const auto from = tool.to_view(tool.position({item_kind::screen, connecting}));
        const point start{from.x + 144 * scale, from.y + 22 * scale};
        const point target{last.x - bounds.x, last.y - bounds.y};
        const auto middle = (start.x + target.x) / 2;
        segment(used, start, {middle, start.y}, colors.accent, {});
        segment(used, {middle, start.y}, {middle, target.y}, colors.accent, {});
        segment(used, {middle, target.y}, target, colors.accent, {});
    }

    for (const auto& port : ports)
    {
        auto area = port.bounds;
        area.x -= bounds.x;
        area.y -= bounds.y;
        draw(used, area, colors.accent, 9);
    }

    for (const auto& screen : screen_areas)
    {
        if (std::ranges::find(selected, screen.item) != selected.end() && screen.bounds.width > 0 &&
            screen.bounds.height > 0)
        {
            draw(used,
                 {screen.bounds.x - bounds.x, screen.bounds.y - bounds.y, 2, screen.bounds.height},
                 colors.accent, 8);
        }
    }

    while (edges.size() > used)
    {
        tree.remove(edges.back());
        edges.pop_back();
    }
}

/// @brief Build immutable geometry and paint while retaining capture ownership between frames.
ui::paint_snapshot canvas::arrange(ui::layout_rect bounds, ui::layout_engine& layout,
                                   ui::paint_engine& paint, const canvas_colors& colors)
{
    const diagnostics::operation_scope scope{impl_->sinks, {"editor.flow.canvas", "editor.flow"}};
    const auto& source = impl_->tool.edit().current();
    impl_->bounds = bounds;
    impl_->colors = colors;
    ui::paint_style background;
    background.fill = background.clip = true;
    background.color = colors.background;
    impl_->tree.set_paint(impl_->root, background);
    for (auto it = impl_->nodes.begin(); it != impl_->nodes.end();)
    {
        if (std::ranges::find(source.graph.screens, it->first, &ui_content::flow_screen::id) ==
            source.graph.screens.end())
        {
            impl_->input.unbind(it->second);
            impl_->tree.remove(it->second);
            it = impl_->nodes.erase(it);
        }
        else
        {
            ++it;
        }
    }

    impl_->labels.clear();
    impl_->screen_areas.clear();
    impl_->ports.clear();
    for (const auto& screen : source.graph.screens)
    {
        const item_ref item{item_kind::screen, screen.id};
        auto found = impl_->nodes.find(screen.id);
        if (found == impl_->nodes.end())
        {
            found = impl_->nodes.emplace(screen.id, impl_->create(item)).first;
        }

        const auto point = impl_->tool.to_view(impl_->tool.position(item));
        const auto scale = static_cast<float>(impl_->tool.zoom());
        ui::layout_rect area{static_cast<float>(point.x), static_cast<float>(point.y), 144 * scale,
                             44 * scale};
        impl_->rect(found->second, area, colors.surface, 5);
        impl_->screen_areas.push_back({item, clipped(area, bounds)});
        const auto socket = std::clamp(12.F * scale, 8.F, 18.F);
        impl_->ports.push_back({item, clipped({area.x + area.width - socket / 2,
                                               area.y + (area.height - socket) / 2, socket, socket},
                                              bounds)});
        if (area.height >= 20)
        {
            const auto caption = impl_->tool.caption(item);
            const auto kind = std::string{assets::format_type(screen.asset.type)};
            impl_->label(item, caption, {area.x + 3, area.y, area.width - 11, area.height / 2});
            impl_->label(item, kind,
                         {area.x + 3, area.y + area.height / 2, area.width - 11, area.height / 2});
        }
    }

    impl_->connections();
    impl_->tree.set_viewport(bounds);
    impl_->source = impl_->tree.snapshot();
    impl_->geometry = layout.calculate(impl_->source);
    return paint.calculate(impl_->source, impl_->geometry);
}
} // namespace atlas::editor_flow
