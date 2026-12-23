/** @file @brief Compose Inspector sections, property rows and contextual commands. */
#include "designer_authoring.hpp"
#include "designer_inspector_fields.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <format>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Authored values are independent of preview handles.
using element = ui_content::element;
/// @brief Fallback control color before theme resolution.
constexpr std::array<float, 4> background{0.14F, 0.21F, 0.30F, 1};
/// @brief Transparent color for informational labels.
constexpr std::array<float, 4> clear{0, 0, 0, 0};
/// @brief Stable groups of available authored fields.
constexpr std::array sections{"Identity",         "Parent slot", "Layout",
                              "Visual transform", "Appearance",  "Interaction"};

/// @brief Build an Inspector command with a stable logical target.
control& button(panel_plan& plan, ui::layout_rect bounds, std::string label, std::string target)
{
    return plan.controls.emplace_back(bounds, background, std::move(label),
                                      control_action{control_kind::designer, std::move(target)});
}

/// @brief Offer one-element actions in the applicable section.
void inspector_actions(panel_plan& plan, ui::layout_rect row, const element& node,
                       std::string_view section)
{
    const auto x = row.x;
    const auto width = row.width;
    auto y = row.y;

    if (section == "Identity")
    {
        button(plan, {x, y, width, 23}, "Wrap with container", "wrap");
        y += 25;
        if (!node.parent.empty())
        {
            button(plan, {x, y, width, 23}, "Duplicate selection", "duplicate");
            y += 25;
            plan.controls.emplace_back(ui::layout_rect{x, y, width, 23}, background,
                                       "Remove subtree", control_action{control_kind::remove, {}});
            y += 25;
        }

        if (std::holds_alternative<ui::overlay_layout>(node.panel))
        {
            if (node.widget)
            {
                plan.controls.emplace_back(
                    ui::layout_rect{x, y, width, 23}, background, "Open widget source",
                    control_action{control_kind::assets_open, assets::format_id(node.widget->id)});
            }
            else
            {
                button(plan, {x, y, width, 23}, "Migrate Overlay layers", "normalize");
            }
        }
    }
    else if (section == "Layout")
    {
        plan.controls.emplace_back(ui::layout_rect{x, y, width, 23}, background,
                                   node.requested.visible ? "Visible" : "Hidden",
                                   control_action{control_kind::toggle_visible, {}});
    }
    else if (section == "Appearance")
    {
        auto& target = plan.controls.emplace_back(
            ui::layout_rect{x, y, width, 23}, background, "Drop texture or material",
            control_action{control_kind::drop_asset, node.id});
        target.destination = ui::drop_target_options{{"atlas.asset"}, ui::drag_operations::copy};
        if (node.material)
        {
            plan.controls.emplace_back(
                ui::layout_rect{x, y + 25, width, 23}, background, "Edit shared material",
                control_action{control_kind::assets_select, assets::format_id(node.material->id)});
        }
    }
    else if (section == "Interaction")
    {
        button(plan, {x, y, width, 23}, node.interaction ? "Remove input behavior" : "Enable input",
               "interaction");
    }
}
} // namespace

/// @brief Draw fields and derived context within the Inspector dock.
void designer_authoring::append_inspector(panel_plan& plan, ui::layout_rect bounds,
                                          const document_session& session,
                                          std::optional<ui::layout_geometry> resolved)
{
    if (bounds.width < 148 || bounds.height < 160)
    {
        return;
    }

    const auto& node = designer_inspector::selected_element(session);
    const auto x = bounds.x + 8;
    auto y = bounds.y + 32;
    const auto width = bounds.width - 16;
    plan.controls.emplace_back(
        ui::layout_rect{x, y, width, 23}, clear,
        (node.name.empty() ? node.id : node.name) + " [" +
            (node.widget ? "Widget" : element_type_names.at(node.panel.index())) + "]");
    y += 25;
    if (binding_property_)
    {
        append_binding_picker(plan, {x, y, width, bounds.y + bounds.height - y - 8.F}, session);
        return;
    }

    for (std::size_t i = 0; i < sections.size(); ++i)
    {
        constexpr std::array short_names{"Name", "Slot", "Layout", "Transform", "Paint", "Input"};
        const auto row = i / 3;
        const auto w = (width - 8) / 3;
        auto& tab = button(
            plan,
            {x + static_cast<float>(i % 3) * (w + 4), y + static_cast<float>(row) * 25, w, 23},
            sections[i], std::string{"section:"} + sections[i]);
        tab.enabled = i != 1 || !node.parent.empty();
        tab.color_key = section_ == sections[i] ? "accent" : "control";
        tab.display_label = short_names[i];
    }

    y += 52;
    append_fields(plan, {x, y, width, bounds.y + bounds.height - y}, session,
                  bounds.height >= 310.F ? resolved : std::nullopt);
}

/// @brief Arrange typed property rows and their adjacent binding actions.
void designer_authoring::append_fields(panel_plan& plan, ui::layout_rect bounds,
                                       const document_session& session,
                                       std::optional<ui::layout_geometry> resolved)
{
    const auto x = bounds.x;
    const auto width = bounds.width;
    auto y = bounds.y;
    const auto& node = designer_inspector::selected_element(session);
    auto fields = designer_inspector::common_fields(session, section_, selected_ids_);
    if (section_ == "Parent slot" && !node.parent.empty())
    {
        const auto parent =
            std::ranges::find(session.document().elements, node.parent, &element::id);
        auto context = std::string{"Parent slot: "} + element_type_names.at(parent->panel.index());
        if (node.paint.layer != 0)
        {
            context += std::format(" | Legacy layer {}", node.paint.layer);
        }

        plan.controls.emplace_back(ui::layout_rect{x, y, width, 23}, clear, std::move(context));
        y += 25;
    }

    if (section_ == "Layout" && resolved && selected_ids_.empty())
    {
        const auto [left, top, w, h] = resolved->bounds;
        plan.controls.emplace_back(
            ui::layout_rect{x, y, width, 23}, clear,
            std::format("Resolved viewport bounds {:.0f}, {:.0f}, {:.0f}, {:.0f} dp", left, top,
                        left + w, top + h));
        y += 25;
    }

    const auto limit = bounds.y + bounds.height - 88;
    const auto available = static_cast<std::size_t>(std::max(0.F, (limit - y) / 25));
    inspector_offset_ =
        std::min(inspector_offset_, fields.size() - std::min(available, fields.size()));
    const auto end = std::min(inspector_offset_ + available, fields.size());
    for (auto i = inspector_offset_; i < end; ++i)
    {
        const auto& field = fields[i];
        const auto label =
            field.name + (field.units.empty() ? "" : " (" + field.units + ")") + ": ";
        const auto value = editing_ == field.name ? editor_field_caption(draft_)
                           : field.mixed          ? "Mixed"
                                                  : field.value;
        const auto property = bindable(field.name);
        const auto* route = property ? bound(node, *property) : nullptr;
        const bool offer = property && selected_ids_.empty() && !node.widget;
        auto& item = button(plan, {x, y, offer ? width - 56.F : width, 23}, label + value,
                            "field:" + field.name);
        item.enabled = !route;
        item.help = route ? "Authored literal retained while the property is bound"
                          : "Enter to commit. Escape to cancel.";
        if (offer)
        {
            button(plan, {x + width - 52.F, y, 52.F, 23}, route ? "Bound" : "Bind",
                   "bind:" + field.name);
        }

        y += 25;
    }

    if (inspector_offset_ > 0 || end < fields.size())
    {
        if (inspector_offset_ > 0)
        {
            button(plan, {x, y, width / 2 - 2, 23}, "Earlier fields", "less");
        }

        if (end < fields.size())
        {
            button(plan, {x + width / 2 + 2, y, width / 2 - 2, 23}, "More fields", "more");
        }

        return;
    }

    if (selected_ids_.empty())
    {
        if (section_ == "Layout" && !node.widget)
        {
            append_visibility(plan, {x, y, width, 23.F}, node);
            return;
        }

        inspector_actions(plan, {x, y, width, 23}, node, section_);
    }
}

/// @brief Keep visibility's authored literal beside the bound state.
void designer_authoring::append_visibility(panel_plan& plan, ui::layout_rect row,
                                           const ui_content::element& node)
{
    const auto* route = bound(node, ui::property::visible);
    if (route)
    {
        auto& literal = button(plan, {row.x, row.y, row.width - 56.F, 23},
                               node.requested.visible ? "Visible" : "Hidden", "literal");
        literal.enabled = false;
    }
    else
    {
        plan.controls.emplace_back(ui::layout_rect{row.x, row.y, row.width - 56.F, 23}, background,
                                   node.requested.visible ? "Visible" : "Hidden",
                                   control_action{control_kind::toggle_visible, {}});
    }

    button(plan, {row.x + row.width - 52.F, row.y, 52.F, 23}, route ? "Bound" : "Bind",
           "bind:Visible");
}
} // namespace atlas::editor
