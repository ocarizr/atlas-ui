/** @file @brief Dedicated semantic inspector controls and single-revision Apply. */
#include "accessibility_inspector.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <charconv>

namespace atlas::editor
{
namespace
{
/// @brief Scalar fields share the serialized accessibility vocabulary.
constexpr std::array fields{"name",    "description",   "name-key",      "description-key",
                            "value",   "invoke-action", "select-action", "number",
                            "minimum", "maximum"};
constexpr std::array roles{
    "group", "text",      "image",    "button", "tab-group",       "tab",
    "list",  "list-item", "checkbox", "slider", "scroll-container"}; ///< Role labels.
constexpr std::array modes{"Inferred", "Explicit", "Decorative"};    ///< Descriptor modes.

/// @brief Place one field or command using the shared Inspector styling.
void append_control(panel_plan& plan, float y, std::string label, std::string action)
{
    const auto area = plan.inspector;
    plan.controls.push_back({{area.x + 8, y, area.width - 16, 24},
                             {0.14F, 0.21F, 0.30F, 1},
                             std::move(label),
                             {control_kind::accessibility, std::move(action)}});
}
} // namespace

/// @brief Defer pagination until the Inspector knows the space available for the new selection.
void accessibility_inspector::reveal(std::string_view field)
{
    reveal_ = field;
}

/// @brief Retire stale drafts when the selected asset or its revision changes.
void accessibility_inspector::synchronize(const document_session& session)
{
    if (owner_ == session.identity() && element_ == session.selected() &&
        revision_ == session.revision_id())
    {
        return;
    }

    const auto selected = std::ranges::find(session.document().elements, session.selected(),
                                            &ui_content::element::id);
    element_ = session.selected();
    owner_ = session.identity();
    revision_ = session.revision_id();
    draft_ = selected->accessible.value_or(ui::accessible_element{.name = selected->caption});
    mode_ = selected->decorative ? 2U : selected->accessible ? 1U : 0U;
    field_.clear();
    status_.clear();
}

/// @brief Present a bounded field page using ordinary accessible Atlas controls.
void accessibility_inspector::append(panel_plan& plan, const document_session& session,
                                     bool dedicated)
{
    synchronize(session);
    const auto area = plan.inspector;
    const auto add = [&](float y, std::string label, std::string action)
    {
        append_control(plan, y, std::move(label), std::move(action));
    };
    if (!visible && !dedicated)
    {
        add(area.y + area.height - 30, "Accessibility...", "toggle");
        return;
    }

    std::erase_if(plan.controls,
                  [&](const auto& item)
                  {
                      return item.bounds.x >= area.x && item.bounds.x < area.x + area.width &&
                             item.bounds.y >= area.y && item.bounds.y < area.y + area.height;
                  });
    if (dedicated)
    {
        append_dedicated(plan);
        return;
    }

    add(area.y + 4, "Accessibility | Back", "toggle");
    add(area.y + 32, std::string{"Mode: "} + modes[mode_], "mode");
    const std::size_t rows = static_cast<std::size_t>(std::max(1.f, (area.height - 180) / 28));
    const auto pages = (fields.size() + rows - 1) / rows;
    page_ %= pages;
    if (mode_ == 1)
    {
        add(area.y + 60, std::string{"Role: "} + roles[static_cast<std::size_t>(draft_.role)],
            "role");
        for (std::size_t i = page_ * rows; i < std::min(fields.size(), (page_ + 1) * rows); ++i)
        {
            const auto field = std::string{fields[i]};
            add(area.y + 88 + static_cast<float>(i % rows) * 28,
                field + ": " + (field_ == field ? std::string{text_.value()} + " |" : value(field)),
                "field:" + field);
        }
    }

    const auto bottom = area.y + area.height;
    add(bottom - 114, "Selected: " + std::string{draft_.selected ? "yes" : "no"}, "selected");
    add(bottom - 86, "Checked: " + std::string{draft_.checked ? "yes" : "no"}, "checked");
    add(bottom - 58, field_.empty() ? "Apply | " + status_ : "Enter: confirm / Esc: cancel",
        "apply");
    add(bottom - 30,
        "Fields " + std::to_string(page_ + 1) + "/" + std::to_string(pages) + " | Next", "next");
}

/// @brief Keep staged fields and outcome controls in different rows at the initial window size.
void accessibility_inspector::append_dedicated(panel_plan& plan)
{
    const auto area = plan.inspector;
    const auto top = area.y + 4.F;
    const auto bottom = area.y + area.height;
    append_control(plan, top, std::string{"Mode: "} + modes[mode_], "mode");
    if (mode_ == 1)
    {
        append_control(plan, top + 28.F,
                       std::string{"Role: "} + roles[static_cast<std::size_t>(draft_.role)],
                       "role");
        const bool checked = draft_.role == accessibility::role::checkbox;
        const bool selectable = draft_.role == accessibility::role::tab ||
                                draft_.role == accessibility::role::list_item;
        const auto rows = static_cast<std::size_t>(
            std::max(1.F, (area.height - (checked || selectable ? 144.F : 116.F)) / 28.F));
        const auto pages = (fields.size() + rows - 1) / rows;
        if (const auto found = std::ranges::find(fields, reveal_); found != fields.end())
        {
            page_ = static_cast<std::size_t>(found - fields.begin()) / rows;
        }

        reveal_.clear();
        page_ %= pages;
        for (std::size_t i = page_ * rows; i < std::min(fields.size(), (page_ + 1) * rows); ++i)
        {
            const std::string field{fields[i]};
            const auto text = field_ == field ? std::string{text_.value()} + " |" : value(field);
            append_control(plan, top + 56.F + static_cast<float>(i % rows) * 28.F,
                           field + ":" + (text.empty() ? "" : " " + text), "field:" + field);
        }

        if (checked)
        {
            append_control(plan, bottom - 84.F, draft_.checked ? "Checked: yes" : "Checked: no",
                           "checked");
        }
        else if (selectable)
        {
            append_control(plan, bottom - 84.F, draft_.selected ? "Selected: yes" : "Selected: no",
                           "selected");
        }

        if (pages > 1)
        {
            append_control(plan, bottom - 56.F,
                           "Next fields (" + std::to_string(page_ + 1) + "/" +
                               std::to_string(pages) + ")",
                           "next");
        }
    }

    append_control(plan, bottom - 28.F,
                   field_.empty() ? "Apply semantics" : "Enter confirms · Esc cancels", "apply");
}

/// @brief Stage inspector operations and apply semantics through one source transaction.
bool accessibility_inspector::execute(std::string_view command, document_session& session)
{
    synchronize(session);
    if (command == "toggle")
    {
        visible = !visible;
        field_.clear();
    }
    else if (command == "mode")
    {
        mode_ = (mode_ + 1) % 3;
        field_.clear();
    }
    else if (command == "role")
    {
        draft_.role = static_cast<accessibility::role>((static_cast<unsigned>(draft_.role) + 1) %
                                                       roles.size());
    }
    else if (command == "selected")
    {
        draft_.selected = !draft_.selected;
    }
    else if (command == "checked")
    {
        draft_.checked = !draft_.checked;
    }
    else if (command == "next")
    {
        ++page_;
        field_.clear();
    }
    else if (command.starts_with("field:"))
    {
        const auto field = command.substr(6);
        if (std::ranges::find(fields, field) == fields.end())
        {
            status_ = "Unknown accessibility field";
            return false;
        }

        if (admit_field(text_.begin(value(field)), status_))
        {
            field_ = field;
        }
    }
    else if (command == "apply")
    {
        if (!field_.empty())
        {
            status_ = "Confirm or cancel the active field first";
            return false;
        }

        if (!session.set_accessibility(mode_ == 1 ? std::optional{draft_} : std::nullopt,
                                       mode_ == 2))
        {
            status_ = "Invalid accessibility settings";
            return false;
        }

        revision_ = session.revision_id();
        status_ = "Applied";
    }
    else
    {
        status_ = "Unknown accessibility inspector command";
        return false;
    }

    return true;
}

/// @brief Expose exclusive keyboard ownership while a text draft is active.
bool accessibility_inspector::editing() const noexcept
{
    return !field_.empty();
}

/// @brief Collect committed text without dispatching navigation or mutating source assets.
bool accessibility_inspector::input(std::span<const input::event> events, document_session& session)
{
    synchronize(session);
    if (field_.empty())
    {
        return false;
    }

    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset)
        {
            field_.clear();
            break;
        }

        if (event.kind == input::event_kind::text_input)
        {
            (void)text_.append(event.control);
        }

        if (event.kind != input::event_kind::control_changed ||
            event.device.kind != input::device_kind::keyboard || event.value.x == 0)
        {
            continue;
        }

        if (event.control == static_cast<unsigned>(input::key::backspace))
        {
            text_.backspace();
        }
        else if (event.control == static_cast<unsigned>(input::key::escape))
        {
            field_.clear();
            break;
        }
        else if (event.control == static_cast<unsigned>(input::key::enter))
        {
            if (!assign({field_, text_.value()}))
            {
                status_ = "Expected a finite scalar in range";
                break;
            }

            field_.clear();
            status_.clear();

            break;
        }
    }

    return true;
}
} // namespace atlas::editor
