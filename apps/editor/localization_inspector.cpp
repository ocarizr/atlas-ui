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
} // namespace

void localization_panel::inspector(panel_plan& plan, ui::layout_rect area)
{
    const auto x = area.x + 6.F;
    const auto width = area.width - 12.F;
    auto y = area.y + 32.F;
    const auto row = [&](float height = 23.F)
    {
        const auto top = y;
        y += height + 3.F;
        return ui::layout_rect{x, top, width, height};
    };
    const auto label = [&](std::string value)
    {
        plan.controls.push_back({.bounds = row(),
                                 .color = transparent,
                                 .label = std::move(value),
                                 .role = accessibility::role::text});
    };
    if (current())
    {
        auto revision = row();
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
        label(field_->label);
        command(
            plan, row(field_->multiline ? 118.F : 26.F), field_->label, "field",
            []
            {
            },
            true, true);
        auto& field_control = plan.controls.back();
        field_control.color_key = "control";
        field_control.authored_caption = field_caption(field_->text);
        field_control.wrap = field_->multiline;
        if (field_->multiline)
        {
            field_control.locale = selection_.locale;
            field_control.right_to_left =
                current()->document.language(selection_.locale).direction ==
                localization::text_direction::right_to_left;
        }

        if (field_->locale_tag)
        {
            auto left = row();
            left.width = width * 0.5F - 2.F;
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

        auto apply = row();
        apply.width = width / 2.F - 2.F;
        auto cancel = apply;
        cancel.x += width / 2.F + 2.F;
        command(plan, apply, field_->multiline ? "Apply text" : "Apply", "apply",
                [this]
                {
                    apply_field();
                });
        command(plan, cancel, "Cancel", "cancel",
                [this]
                {
                    field_.reset();
                });
        label(field_->multiline ? "Enter: new line    Ctrl+Enter: apply" : "Enter: apply");
    }
    else if (current())
    {
        auto literal = row();
        literal.width = width / 2.F - 2.F;
        auto plural = literal;
        plural.x += width / 2.F + 2.F;
        const auto add_key = [this](bool multiple)
        {
            begin_field("New source key", {}, 128,
                        [this, multiple](std::string_view key)
                        {
                            current()->document.add_key(key, multiple);
                            search_.begin({});
                            missing_only_ = false;
                            selection_ = {std::string{key}, current()->document.source().fallback};
                            reference_.clear();
                            category_ = localization::plural_category::other;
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

        if (!selection_.key.empty())
        {
            auto& document = current()->document;
            const auto& locale = document.language(selection_.locale);
            const auto* raw = selected_message();
            const auto form = selected_form();
            label(selection_.key + " · " + locale.tag);
            if (form)
            {
                const auto segment = width / 6.F;
                for (std::size_t index = 0; index < form_names.size(); ++index)
                {
                    const auto category = static_cast<localization::plural_category>(index);
                    command(
                        plan, {x + static_cast<float>(index) * segment, y, segment - 2.F, 23.F},
                        form_names[index], "form/" + std::to_string(index),
                        [this, category]
                        {
                            category_ = category;
                        },
                        true, category_ == category);
                }

                y += 26.F;
            }

            auto edit_row = row();
            edit_row.width = width * 0.47F;
            auto clear_row = edit_row;
            clear_row.x = x + edit_row.width + 4.F;
            clear_row.width = width - edit_row.width - 4.F;
            command(plan, edit_row, "Edit text", "edit",
                    [this]
                    {
                        begin_edit();
                    });
            const bool target = locale.tag != document.source().fallback;
            if (raw && target)
            {
                command(plan, clear_row, "Mark missing", "clear",
                        [this]
                        {
                            current()->document.clear(selection_.locale, selection_.key);
                        });
            }

            std::optional<std::string> value;
            if (raw)
            {
                value = form ? raw->forms.at(static_cast<std::size_t>(*form)) : raw->text;
            }
            if (value && form && *form != localization::plural_category::other)
            {
                command(plan, row(), "Remove form", "clear-form",
                        [this, form]
                        {
                            current()->document.clear(selection_.locale, selection_.key, form);
                        });
            }

            label(!value           ? "Authored · Missing"
                  : value->empty() ? "Authored · Intentionally empty"
                                   : "Authored text");
            const auto available = area.y + area.height - y - 84.F;
            if (available > 30.F && value && !value->empty())
            {
                localized_text(plan, row(std::min(available * 0.35F, 75.F)), *value, locale.tag,
                               locale.direction);
            }

            const auto& source = document.language(document.source().fallback);
            if (target && area.y + area.height - y >= 150.F)
            {
                const auto* authored = document.authored(source.tag, selection_.key);
                const auto& original = authored->text ? authored->text : authored->forms.back();
                label("Source · " + source.tag);
                localized_text(plan, row(24.F), original->empty() ? "Empty" : *original, source.tag,
                               source.direction);
            }

            if (area.y + area.height - y >= 52.F)
            {
                const auto resolved = document.resolve(locale.tag, selection_.key, category_);
                label("Resolved · " + resolved.locale +
                      (resolved.locale != locale.tag ? " fallback" : "") +
                      (resolved.direction == localization::text_direction::right_to_left
                           ? " · RTL"
                           : " · LTR"));
                const auto height = std::min(115.F, area.y + area.height - y - 56.F);
                if (height >= 19.F)
                {
                    localized_text(plan, row(height),
                                   resolved.text.empty() ? "Empty" : resolved.text, resolved.locale,
                                   resolved.direction);
                }
            }
        }
    }
    else
    {
        label("Open or create a collection");
    }

    if (!status_.empty())
    {
        localized_text(plan, {x, area.y + area.height - 52.F, width, 47.F}, status_, "en",
                       localization::text_direction::left_to_right);
    }
}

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
    const auto kind = element->accessible->name_key == selection_.key ? " · Accessible name"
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
    const auto resolved = document.resolve(selection_.locale, selection_.key, category_);
    const auto& root = elements.front().requested;
    const ui::layout_extent canvas{root.width_fixed && root.width > 0.F ? root.width : 420.F,
                                   root.height_fixed && root.height > 0.F ? root.height : 280.F};
    const auto handle = widget.preview_element(element->id);
    const auto geometry = layout.update(widget.preview(), {0, 0, canvas.width, canvas.height});
    const auto measured = geometry.find(handle);
    std::string fit = "Element has no preview bounds";
    if (measured && measured->bounds.width > 0.F && measured->bounds.height > 0.F)
    {
        const auto shape = ui_text::shape(
            {.text = resolved.text,
             .locale = resolved.locale,
             .size = 14.F,
             .width = measured->bounds.width,
             .right_to_left = resolved.direction == localization::text_direction::right_to_left},
            sinks_);
        fit = shape.size.width <= measured->bounds.width &&
                      shape.size.height <= measured->bounds.height
                  ? "Fits in element"
                  : "Exceeds element bounds";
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
