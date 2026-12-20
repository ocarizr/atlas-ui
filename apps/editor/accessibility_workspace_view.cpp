/** @file @brief Semantic tree, findings, overlays and Inspector context in native chrome. */
#include "accessibility_workspace.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Use the dock surface for passive labels.
constexpr std::array<float, 4> transparent{0, 0, 0, 0};
/// @brief Use the standard command fill.
constexpr std::array<float, 4> button{0.14F, 0.21F, 0.30F, 1};
/// @brief Reserve a small gutter between rows.
constexpr float pitch = 25.F;

/// @brief Render the readable spelling of a runtime role.
std::string_view role_name(accessibility::role value)
{
    constexpr std::array names{"Group", "Text",      "Image",    "Button", "Tab group",       "Tab",
                               "List",  "List item", "Checkbox", "Slider", "Scroll container"};
    return names.at(static_cast<std::size_t>(value));
}

/// @brief Compose a row with the shell palette and workspace command owner.
void row(panel_plan& plan, ui::layout_rect rect, std::string label, std::string command = {},
         std::string help = {}, bool selected = false)
{
    const bool interactive = !command.empty();
    plan.controls.push_back(
        {.bounds = rect,
         .color = interactive ? button : transparent,
         .label = std::move(label),
         .action = {interactive ? control_kind::accessibility_workspace : control_kind::none,
                    std::move(command)},
         .color_key = selected ? "accent" : "",
         .help = std::move(help),
         .role = interactive ? accessibility::role::button : accessibility::role::text});
}

/// @brief Keep a bounded range visible with reachable pagination controls.
std::size_t scroll_rows(panel_plan& plan, ui::layout_rect area, std::size_t count,
                        std::size_t& offset, std::string_view kind)
{
    const auto available = static_cast<std::size_t>(std::max(0.F, area.height / pitch));
    const auto rows = count <= available || available <= 1 ? available : available - 1;
    offset = std::min(offset, count > rows ? count - rows : 0);
    if (rows && rows < count && available > 1)
    {
        const float width = (area.width - 4.F) * 0.5F;
        const auto y = area.y + static_cast<float>(rows) * pitch;
        if (offset)
        {
            row(plan, {area.x, y, width, 22}, "Previous " + std::string{kind},
                std::string{kind} + "-previous");
        }

        if (offset + rows < count)
        {
            row(plan, {area.x + width + 4.F, y, width, 22}, "More " + std::string{kind},
                std::string{kind} + "-next");
        }
    }

    return std::min(count - offset, rows);
}

/// @brief Name the parts of one displayed semantic text value at the call site.
struct semantic_text
{
    std::string_view field;  ///< Inspector field name.
    std::string_view value;  ///< Resolved text for the current preview.
    std::string_view key;    ///< Authored localization key, if present.
    std::string_view origin; ///< Literal or inferred source for unkeyed values.
};
} // namespace

/// @brief Place the workspace commands above the widget preview.
void accessibility_workspace::append_toolbar(panel_plan& plan, ui::layout_rect area) const
{
    const auto width = (area.width - 8.F) / 3.F;
    if (width < 40.F || area.height < 24.F)
    {
        return;
    }

    row(plan, {area.x, area.y, width, 24}, "Run Checks", walking_ ? "" : "checks");
    row(plan, {area.x + width + 4.F, area.y, width, 24},
        walking_ ? "End Walkthrough" : "Start Walkthrough", "walkthrough");
    row(plan, {area.x + (width + 4.F) * 2.F, area.y, width, 24},
        overlay_ ? "Hide overlays" : "Show overlays", "overlay");
}

/// @brief Indent by semantic ancestry and highlight the selected authored owner.
void accessibility_workspace::append_tree(panel_plan& plan, ui::layout_rect area,
                                          std::string_view selection)
{
    if (area.width < 60.F)
    {
        return;
    }

    if (semantics_.empty() && area.height >= pitch)
    {
        row(plan, {area.x, area.y, area.width, 22}, "No exposed semantic nodes");
    }

    const auto count = scroll_rows(plan, area, semantics_.size(), tree_offset_, "tree");
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& item = semantics_[tree_offset_ + i];
        const auto indent = std::min(static_cast<float>(item.depth) * 12.F, area.width * 0.4F);
        auto label = item.element + " | " + std::string{role_name(item.node.kind)};
        if (!item.node.name.empty())
        {
            label += " | " + item.node.name;
        }

        row(plan,
            {area.x + indent, area.y + static_cast<float>(i) * pitch, area.width - indent, 22},
            std::move(label), "select:" + item.element, item.node.description,
            item.element == selection);
    }
}

/// @brief Show bounded results and a correction for the selected finding.
void accessibility_workspace::append_findings(panel_plan& plan, ui::layout_rect area)
{
    if (area.width < 80.F || area.height < pitch)
    {
        return;
    }

    const std::string status = !checked_           ? "Run Checks to inspect this widget."
                               : findings_.empty() ? "No findings"
                               : findings_.size() == 1
                                   ? "1 finding"
                                   : std::to_string(findings_.size()) + " findings";
    row(plan, {area.x, area.y, area.width, 22},
        status + " | Names, localization keys, Tab entry and focus links");
    area.y += pitch;
    area.height -= pitch;
    if (selected_finding_ && area.height >= pitch)
    {
        row(plan, {area.x, area.y, area.width, 22}, findings_[*selected_finding_].correction);
        area.y += pitch;
        area.height -= pitch;
    }

    if (findings_.empty() && area.height >= pitch)
    {
        row(plan, {area.x, area.y, area.width, 22},
            "Test with a screen reader and check contrast manually.");
    }

    const auto count = scroll_rows(plan, area, findings_.size(), findings_offset_, "finding");
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto index = findings_offset_ + i;
        const auto& item = findings_[index];
        row(plan, {area.x, area.y + static_cast<float>(i) * pitch, area.width, 22},
            item.element + " | " + item.issue, "finding:" + std::to_string(index), item.correction,
            index == selected_finding_);
    }
}

/// @brief Outline semantic bounds and place the selected node's label in the preview header.
void accessibility_workspace::append_preview(panel_plan& plan, ui::layout_rect annotation,
                                             const document_session& document) const
{
    const auto focus = walking_ ? widget_->authored_id(focused_) : std::string{document.selected()};
    if (walking_)
    {
        plan.preview_selection = document.preview_element(focus);
    }

    if (overlay_)
    {
        const auto logical = [](accessibility::rectangle bounds)
        {
            return ui::layout_rect{static_cast<float>(bounds.x), static_cast<float>(bounds.y),
                                   static_cast<float>(bounds.width),
                                   static_cast<float>(bounds.height)};
        };
        const semantic_row* selected = nullptr;
        for (const auto& item : semantics_)
        {
            const auto& node = item.node;
            if (!selected && item.element == focus)
            {
                selected = &item;
            }

            if (!node.offscreen)
            {
                plan.semantic_outlines.push_back(
                    ui::intersect_clip(logical(node.bounds), logical(node.clip)));
            }
        }

        if (selected && annotation.width >= 80.F)
        {
            const auto& node = selected->node;
            row(plan, annotation,
                std::string{role_name(node.kind)} + " | " +
                    (node.name.empty() ? "No name" : node.name) +
                    (node.focusable ? " | Focusable" : " | No focus"));
            plan.controls.back().ellipsis = true;
        }
    }
}

/// @brief Keep focus history and replay controls clear of the widget content.
void accessibility_workspace::append_walkthrough(panel_plan& plan, ui::layout_rect area,
                                                 const document_session& document) const
{
    if (area.height < pitch || area.width < 80.F)
    {
        return;
    }

    auto caption = std::string{"Focus path"};
    for (const auto& visited : path_)
    {
        caption += " > " + visited;
    }

    if (path_.empty())
    {
        caption += " | Tab or arrow keys to begin";
    }

    row(plan, {area.x, area.y, area.width, 22}, caption + " | Esc ends walkthrough");

    const auto& source = document.document();
    // The replay buttons enqueue the exact authored action ID, including group-scoped routes.
    auto append_actions =
        [&](ui::focus_navigation_actions actions, std::string_view scope, float& x, float& y)
    {
        const std::array ids{actions.left, actions.right, actions.up,
                             actions.down, actions.next,  actions.previous};
        const std::array names{"Left", "Right", "Up", "Down", "Next", "Previous"};
        for (std::size_t i = 0; i < ids.size(); ++i)
        {
            if (!ids[i])
            {
                continue;
            }

            constexpr float width = 110;
            if (x + width > area.x + area.width)
            {
                x = area.x + 4;
                y += pitch;
            }

            if (y + 22.F > area.y + area.height || width > area.width - 4.F)
            {
                return;
            }

            const auto name = "Replay " + std::string{names[i]};
            const auto label = scope.empty() ? name : name + " | " + std::string{scope};
            row(plan, {x, y, width, 22}, label, "replay:" + std::to_string(ids[i]),
                "Replay semantic gamepad navigation action " + std::to_string(ids[i]));
            x += width + 4;
        }
    };
    auto x = area.x + 4.F;
    auto y = area.y + pitch;
    if (source.focus_input)
    {
        append_actions(source.focus_input->actions, {}, x, y);
    }

    for (const auto& element : source.elements)
    {
        if (element.focus_scope)
        {
            append_actions(element.focus_scope->actions, element.id, x, y);
        }
    }
}

/// @brief Switch between read-only runtime semantics and staged authoring.
void accessibility_workspace::append_inspector_tabs(panel_plan& plan, ui::layout_rect area) const
{
    if (area.width < 100.F || area.height < pitch)
    {
        return;
    }

    const auto width = (area.width - 4.F) * 0.5F;
    row(plan, {area.x, area.y, width, 22}, "Overview", "overview", {}, !editing_);
    row(plan, {area.x + width + 4.F, area.y, width, 22}, "Edit semantics", "edit", {}, editing_);
}

/// @brief Present provenance and capabilities for the current authored selection.
void accessibility_workspace::append_summary(panel_plan& plan, ui::layout_rect area,
                                             const document_session& document) const
{
    const auto selected = document.selected();
    const auto& elements = document.document().elements;
    const auto authored = std::ranges::find(elements, selected, &ui_content::element::id);
    const auto found = std::ranges::find(semantics_, selected, &semantic_row::element);
    auto offset = 0.F;
    const auto add = [&](std::string text)
    {
        if (offset + pitch <= area.height)
        {
            row(plan, {area.x, area.y + offset, area.width, 22}, std::move(text));
            offset += pitch;
        }
    };
    add("Authored element | " + std::string{selected});
    if (authored->decorative)
    {
        add("Decorative | Omitted from the semantic tree");
    }
    else if (found == semantics_.end())
    {
        add("This element has no exposed semantic node");
    }
    else
    {
        const auto& node = found->node;
        const auto* metadata = authored->accessible ? &*authored->accessible : nullptr;
        const auto describe = [&](semantic_text text)
        {
            auto label = std::string{text.field} + " | " +
                         (text.value.empty() ? "Empty" : std::string{text.value});
            if (text.key.empty())
            {
                label += " | " + std::string{text.origin};
            }
            else
            {
                label += " | Key " + std::string{text.key};
                const auto locale = locales_.find(text.key);
                label += locale == locales_.end() ? " | Unresolved"
                         : locale->second.empty() ? " | Host resolver"
                                                  : " | Translation from " + locale->second;
            }

            add(std::move(label));
        };
        describe({.field = "Name",
                  .value = node.name,
                  .key = metadata ? std::string_view{metadata->name_key} : std::string_view{},
                  .origin = metadata ? "Literal" : "Inferred from caption"});
        describe(
            {.field = "Description",
             .value = node.description,
             .key = metadata ? std::string_view{metadata->description_key} : std::string_view{},
             .origin = metadata ? "Literal" : "Inferred"});
        add(std::string{role_name(node.kind)} + (node.focusable ? " | Focusable" : " | No focus") +
            (node.enabled ? " | Enabled" : " | Disabled") + (node.offscreen ? " | Offscreen" : ""));
        add(std::string{"Actions"} + (node.invoke ? " | Invoke" : "") +
            (node.select ? " | Select" : "") + (node.reveal ? " | Reveal" : "") +
            (node.focusable ? " | Focus" : ""));
        if (node.kind == accessibility::role::checkbox)
        {
            add(node.checked ? "State | Checked" : "State | Unchecked");
        }
        else if (node.kind == accessibility::role::tab ||
                 node.kind == accessibility::role::list_item)
        {
            add(node.selected ? "State | Selected" : "State | Unselected");
        }
    }
}
} // namespace atlas::editor
