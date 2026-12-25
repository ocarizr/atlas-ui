/** @file @brief Focused authored text, fallback provenance and referenced widget geometry. */
#include "editor_text_field.hpp"
#include "localization_panel.hpp"
#include <algorithm>
#include <atlas/ui_text/text_layout.hpp>

namespace atlas::editor
{
namespace
{
constexpr std::array<float, 4> transparent{}; ///< Passive chrome text.
/// @brief Plural categories used by the explicit form picker.
constexpr std::array form_names{"zero", "one", "two", "few", "many", "other"};

/// @brief Show provenance in the value's effective language and paragraph direction.
void localized_text(panel_plan& plan, ui::layout_rect area, std::string value, std::string locale,
                    localization::text_direction direction)
{
    plan.controls.push_back(
        {.bounds = area,
         .color = transparent,
         .label = std::move(value),
         .role = accessibility::role::text,
         .wrap = true,
         .right_to_left = direction == localization::text_direction::right_to_left,
         .locale = std::move(locale)});
}

/// @brief Only explicit semantic keys refer to a localization entry in the current widget schema.
bool references(const ui_content::element& node, std::string_view key)
{
    return node.accessible &&
           (node.accessible->name_key == key || node.accessible->description_key == key);
}

/// @brief Keep the caret visible in long drafts without limiting authored text.
std::string field_caption(const input::text_entry& text)
{
    auto caption = editor_field_caption(text);
    const auto caret = text.caret();
    auto start = caret > 100 ? caret - 100 : 0U;
    if (caret != 0)
    {
        auto line = caption.rfind('\n', caret - 1);
        for (unsigned index = 0; index < 2 && line != caption.npos && line != 0; ++index)
        {
            line = caption.rfind('\n', line - 1);
        }

        if (line != caption.npos)
        {
            start = std::max(start, line + 1);
        }
    }

    while (start < caret && (static_cast<unsigned char>(caption[start]) & 0xc0U) == 0x80U)
    {
        ++start;
    }

    auto end = std::min(caption.size(), caret + 804);
    while (end < caption.size() && (static_cast<unsigned char>(caption[end]) & 0xc0U) == 0x80U)
    {
        ++end;
    }

    return caption.substr(start, end - start);
}

/// @brief Measure the same locale, direction, and width used by the preview.
std::string translation_fit(const localization::resolved_text& resolved, ui::layout_rect bounds,
                            const diagnostics::services& sinks)
{
    const auto shape = ui_text::shape(
        {.text = resolved.text,
         .locale = resolved.locale,
         .size = 14.F,
         .width = bounds.width,
         .right_to_left = resolved.direction == localization::text_direction::right_to_left},
        sinks);
    if (const auto* shaped = shape.value_if())
    {
        return shaped->size.width <= bounds.width && shaped->size.height <= bounds.height
                   ? "Fits in element"
                   : "Exceeds element bounds";
    }

    return "Unable to measure the translation";
}
} // namespace

/// @brief Take one row from the Inspector's remaining content area.
static ui::layout_rect take_row(ui::layout_rect& area, float height = 23.F)
{
    const ui::layout_rect row{area.x, area.y, area.width, height};
    area.y += height + 3.F;
    area.height -= height + 3.F;
    return row;
}

/// @brief Make passive Inspector values available to the native accessibility tree.
static void inspector_label(panel_plan& plan, ui::layout_rect& area, std::string value)
{
    plan.controls.push_back({.bounds = take_row(area),
                             .color = transparent,
                             .label = std::move(value),
                             .role = accessibility::role::text});
}

/// @brief Compose collection status, then present its field editor or selected entry.
void localization_panel::inspector(panel_plan& plan, ui::layout_rect area)
{
    const auto bottom = area.y + area.height;
    area = {area.x + 6.F, area.y + 32.F, area.width - 12.F, area.height - 32.F};
    if (current())
    {
        auto revision = take_row(area);
        const ui::layout_rect reload_row{revision.x + revision.width - 112.F, revision.y, 112.F,
                                         revision.height};
        revision.width -= 116.F;
        command(
            plan, reload_row, "Reload source", "reload",
            [this]
            {
                reload();
            },
            current()->source.has_value() && !field_);
        plan.controls.push_back({.bounds = revision,
                                 .color = transparent,
                                 .label = current()->source
                                              ? "Revision " + std::to_string(current()->revision) +
                                                    (dirty() ? " · Unsaved" : " · Saved")
                                              : "New collection",
                                 .role = accessibility::role::text});
    }

    if (field_)
    {
        inspector_field(plan, area);
    }
    else if (current())
    {
        inspector_entry(plan, area);
    }
    else
    {
        inspector_label(plan, area, "Open or create a collection");
    }

    if (!status_.empty())
    {
        localized_text(plan, {area.x, bottom - 52.F, area.width, 47.F}, status_, "en",
                       localization::text_direction::left_to_right);
    }
}

/// @brief Show multiline editing or locale admission without overloading matrix interaction.
void localization_panel::inspector_field(panel_plan& plan, ui::layout_rect area)
{
    if (!field_)
    {
        return;
    }

    auto& field = *field_;
    inspector_label(plan, area, field.label);
    command(
        plan, take_row(area, field.multiline ? 118.F : 26.F), field.label, "field",
        []
        {
        },
        true, true);
    auto& field_control = plan.controls.back();
    field_control.color_key = "control";
    field_control.authored_caption = field_caption(field.text);
    field_control.wrap = field.multiline;
    if (field.multiline)
    {
        field_control.locale = selection_.locale;
        const auto* language = current()->document.language(selection_.locale);
        field_control.right_to_left =
            language && language->direction == localization::text_direction::right_to_left;
    }

    if (field.locale_tag)
    {
        auto left = take_row(area);
        left.width = area.width * 0.5F - 2.F;
        auto right = left;
        right.x += left.width + 4.F;
        using enum localization::text_direction;
        const auto choose = [this](localization::text_direction direction)
        {
            new_direction_ = direction;
            focus_ = control_action{control_kind::localization, "field"};
        };
        command(
            plan, left, "Left to right", "direction-ltr",
            [choose]
            {
                choose(left_to_right);
            },
            true, new_direction_ == left_to_right);
        command(
            plan, right, "Right to left", "direction-rtl",
            [choose]
            {
                choose(right_to_left);
            },
            true, new_direction_ == right_to_left);
    }

    auto apply = take_row(area);
    apply.width = area.width / 2.F - 2.F;
    auto cancel = apply;
    cancel.x += apply.width + 4.F;
    command(plan, apply, field.multiline ? "Apply text" : "Apply", "apply",
            [this]
            {
                apply_field();
            });
    command(plan, cancel, "Cancel", "cancel",
            [this]
            {
                field_.reset();
            });
    inspector_label(plan, area,
                    field.multiline ? "Enter: new line    Ctrl+Enter: apply" : "Enter: apply");
}

/// @brief Offer schema controls only through the source and preserve target-cell ownership.
void localization_panel::inspector_entry(panel_plan& plan, ui::layout_rect area)
{
    auto literal = take_row(area);
    literal.width = area.width / 2.F - 2.F;
    auto plural = literal;
    plural.x += literal.width + 4.F;
    const auto add_key = [this](bool multiple)
    {
        begin_field("New source key", {}, 128,
                    [this, multiple](std::string_view key)
                    {
                        if (!accept(current()->document.add_key(key, multiple)))
                        {
                            return false;
                        }

                        search_.clear();
                        missing_only_ = false;
                        selection_ = {std::string{key}, current()->document.source().fallback};
                        reference_.clear();
                        category_ = localization::plural_category::other;
                        return true;
                    });
    };
    command(plan, literal, "Add key", "add-key",
            [add_key]
            {
                add_key(false);
            });
    command(plan, plural, "Add plural key", "add-plural",
            [add_key]
            {
                add_key(true);
            });
    if (selection_.key.empty())
    {
        return;
    }

    const auto& document = current()->document;
    inspector_label(plan, area, selection_.key + " · " + selection_.locale);
    const auto form = selected_form();
    const auto* raw = selected_message();
    if (form)
    {
        const auto row = take_row(area);
        const auto segment = row.width / 6.F;
        for (std::size_t index = 0; index < form_names.size(); ++index)
        {
            const auto category = static_cast<localization::plural_category>(index);
            command(
                plan,
                {row.x + static_cast<float>(index) * segment, row.y, segment - 2.F, row.height},
                form_names[index], "form/" + std::to_string(index),
                [this, category]
                {
                    category_ = category;
                },
                true, category_ == category);
        }
    }

    auto edit_row = take_row(area);
    edit_row.width = area.width * 0.47F;
    const bool needs_other = !raw && form && *form != localization::plural_category::other;
    command(
        plan, edit_row, "Edit text", "edit",
        [this]
        {
            begin_edit();
        },
        !needs_other);
    if (needs_other)
    {
        inspector_label(plan, area, "Author the other form first");
    }

    if (raw && selection_.locale != document.source().fallback)
    {
        const ui::layout_rect clear{edit_row.x + edit_row.width + 4.F, edit_row.y,
                                    area.width - edit_row.width - 4.F, edit_row.height};
        command(plan, clear, "Mark missing", "clear",
                [this]
                {
                    (void)accept(current()->document.clear({selection_.locale, selection_.key}));
                });
    }

    if (raw && form && *form != localization::plural_category::other &&
        raw->forms.at(static_cast<std::size_t>(*form)))
    {
        command(plan, take_row(area), "Remove form", "clear-form",
                [this, form]
                {
                    (void)accept(
                        current()->document.clear({selection_.locale, selection_.key}, form));
                });
    }

    inspector_provenance(plan, area);
}

/// @brief Explain the authored state and render the source and the resolved preview independently.
void localization_panel::inspector_provenance(panel_plan& plan, ui::layout_rect area)
{
    auto& document = current()->document;
    const auto* table = document.language(selection_.locale);
    const auto* fallback = document.language(document.source().fallback);
    if (!table || !fallback)
    {
        inspector_label(plan, area, "Unable to locate translation table");
        return;
    }

    const auto& locale = *table;
    std::optional<std::string> value;
    if (const auto* raw = selected_message())
    {
        const auto form = selected_form();
        value = form ? raw->forms.at(static_cast<std::size_t>(*form)) : raw->text;
    }

    inspector_label(plan, area,
                    !value           ? "Authored · Missing"
                    : value->empty() ? "Authored · Intentionally empty"
                                     : "Authored text");
    const auto available = area.height - 84.F;
    if (available > 30.F && value && !value->empty())
    {
        localized_text(plan, take_row(area, std::min(available * 0.35F, 75.F)), *value, locale.tag,
                       locale.direction);
    }

    const auto& source = *fallback;
    if (locale.tag != source.tag && area.height >= 150.F)
    {
        const auto* authored = document.authored({source.tag, selection_.key});
        const auto& selected = authored->forms.at(static_cast<std::size_t>(category_));
        const auto original = authored->text
                                  ? *authored->text
                                  : selected.value_or(authored->forms.back().value_or(""));
        inspector_label(plan, area, "Source · " + source.tag);
        localized_text(plan, take_row(area, 24.F), original.empty() ? "Empty" : original,
                       source.tag, source.direction);
    }

    if (area.height >= 52.F)
    {
        const auto preview = document.resolve({locale.tag, selection_.key}, category_);
        if (!preview.has_value())
        {
            inspector_label(plan, area, "Unable to resolve localization preview");
            return;
        }

        const auto& resolved = *preview.value_if();
        inspector_label(
            plan, area,
            "Resolved · " + resolved.locale + (resolved.locale != locale.tag ? " fallback" : "") +
                (resolved.direction == localization::text_direction::right_to_left ? " · RTL"
                                                                                   : " · LTR"));
        const auto height = std::min(115.F, area.height - 56.F);
        if (height >= 19.F)
        {
            localized_text(plan, take_row(area, height),
                           resolved.text.empty() ? "Empty" : resolved.text, resolved.locale,
                           resolved.direction);
        }
    }
}

/// @brief Locate explicit widget references and measure the resolved value in the selected bounds.
void localization_panel::context(panel_plan& plan, ui::layout_rect area, document_session& widget,
                                 ui::layout_engine& layout)
{
    const auto x = area.x + 6.F;
    const auto y = area.y + 32.F;
    const auto width = area.width - 12.F;
    if (selection_.key.empty())
    {
        plan.controls.push_back(
            {{x, y, width, 24.F}, transparent, "Select a translation to inspect"});
        return;
    }

    const auto& elements = widget.document().elements;
    std::vector<const ui_content::element*> referenced;
    for (const auto& element : elements)
    {
        if (references(element, selection_.key))
        {
            referenced.push_back(&element);
        }
    }

    if (referenced.empty())
    {
        plan.controls.push_back({{x, y, width, 24.F},
                                 transparent,
                                 "No matching localization reference in this widget"});
        return;
    }

    auto found = std::ranges::find(referenced, reference_, &ui_content::element::id);
    if (found == referenced.end())
    {
        found = referenced.begin();
    }

    const auto* element = *found;
    const auto next = found + 1 == referenced.end() ? referenced.begin() : found + 1;
    const auto kind = element->accessible && element->accessible->name_key == selection_.key
                          ? " · Accessible name"
                          : " · Accessible description";
    const auto control_width = std::min(width, 310.F);
    if (referenced.size() > 1)
    {
        command(plan, {x, y, control_width, 24.F}, element->id + kind + "  ›", "reference-next",
                [this, id = (*next)->id]
                {
                    reference_ = id;
                });
    }
    else
    {
        plan.controls.push_back({.bounds = {x, y, control_width, 24.F},
                                 .color = transparent,
                                 .label = element->id + kind,
                                 .role = accessibility::role::text});
    }

    auto& document = current()->document;
    const auto preview = document.resolve({selection_.locale, selection_.key}, category_);
    if (!preview.has_value())
    {
        inspector_label(plan, area, "Unable to resolve localization preview");
        return;
    }

    const auto& resolved = *preview.value_if();
    const auto& root = elements.front().requested;
    const ui::layout_extent canvas{root.width_fixed && root.width > 0.F ? root.width : 420.F,
                                   root.height_fixed && root.height > 0.F ? root.height : 280.F};
    const auto handle = widget.preview_element(element->id);
    const auto geometry = layout.update(widget.preview(), {0, 0, canvas.width, canvas.height});
    const auto measured = geometry.find(handle);
    std::string fit = "Element has no preview bounds";
    if (measured && measured->bounds.width > 0.F && measured->bounds.height > 0.F)
    {
        fit = translation_fit(resolved, measured->bounds, sinks_);
    }

    plan.controls.push_back({.bounds = {x, y + 26.F, width, 22.F},
                             .color = transparent,
                             .label = std::move(fit),
                             .role = accessibility::role::text});
    plan.tool.reset();
    plan.preview = {x, y + 52.F, width, area.height - 89.F};
    plan.fitted_preview = canvas;
    plan.preview_selection = handle;
    plan.localized_caption = localized_preview_caption{handle, resolved};
}
} // namespace atlas::editor
