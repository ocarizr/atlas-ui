/** @file @brief Keyboard navigation and explicit multiline translation editing. */
#include "editor_text_field.hpp"
#include "localization_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Move one visible position without arithmetic underflow.
std::size_t adjacent(std::size_t index, std::size_t count, bool forward)
{
    return forward ? std::min(count - 1, index + 1) : index - (index != 0 ? 1U : 0U);
}
} // namespace

/// @brief Encode the canonical locale and key without ambiguous separators.
std::string localization_panel::cell_id(localization_cell target) const
{
    return std::string{"cell/"}.append(target.locale).append("/").append(target.key);
}

/// @brief Associate the Inspector and logical keyboard focus with one cell.
bool localization_panel::select(const cell& value)
{
    if (field_)
    {
        return false;
    }

    if (selection_.key != value.key)
    {
        category_ = localization::plural_category::other;
        reference_.clear();
    }

    selection_ = value;
    ensure_visible_ = true;
    focus_ =
        control_action{control_kind::localization, cell_id({selection_.locale, selection_.key})};
    return true;
}

/// @brief Move relative to the selected cell across visible matrix pages.
void localization_panel::navigate(input::key direction)
{
    if (keys_.empty() || columns_.empty())
    {
        return;
    }

    const auto row = std::ranges::find(keys_, selection_.key);
    const auto column = std::ranges::find(columns_, selection_.locale);
    auto y = row == keys_.end() ? first_row_ : static_cast<std::size_t>(row - keys_.begin());
    auto x = column == columns_.end() ? 0U : static_cast<std::size_t>(column - columns_.begin());
    if (direction == input::key::up || direction == input::key::down)
    {
        y = adjacent(y, keys_.size(), direction == input::key::down);
    }
    else
    {
        x = adjacent(x, columns_.size(), direction == input::key::right);
    }

    (void)select({keys_[y], columns_[x]});
}

/// @brief Look up raw authored content without resolving inherited text.
const localization::message* localization_panel::selected_message() const
{
    return current()->document.authored({selection_.locale, selection_.key});
}

/// @brief Use the target message variant or the source schema for an absent target.
std::optional<localization::plural_category> localization_panel::selected_form() const
{
    const auto& document = current()->document;
    const auto* raw = selected_message();
    const auto* source = document.authored({document.source().fallback, selection_.key});
    return (raw ? raw : source)->text ? std::nullopt : std::optional{category_};
}

/// @brief Start a private edit with the authored field value.
void localization_panel::begin_edit()
{
    if (!current() || selection_.key.empty())
    {
        return;
    }

    compact_context_ = false;
    const auto form = selected_form();
    const auto* message = selected_message();
    if (!message && form && *form != localization::plural_category::other)
    {
        status_ = "Author the other form first";
        return;
    }

    std::string_view value;
    if (message)
    {
        const auto& text =
            form ? message->forms.at(static_cast<std::size_t>(*form)) : message->text;
        if (text)
        {
            value = *text;
        }
    }

    begin_field(
        "Translation text", value, 16384,
        [this, selection = selection_, form](std::string_view text)
        {
            return accept(current()->document.edit({selection.locale, selection.key}, form, text));
        },
        true);
}

/// @brief Validate the initial text before replacing the focused draft field.
void localization_panel::begin_field(std::string label, std::string_view value, std::size_t limit,
                                     edit apply, bool multiline)
{
    input::text_entry entry;
    const auto lines = multiline ? input::text_lines::multiple : input::text_lines::single;
    if (!admit_field(entry.begin(value, limit, lines), status_))
    {
        return;
    }

    field_.emplace(field{std::move(label), std::move(entry), std::move(apply), multiline});
    focus_ = control_action{control_kind::localization, "field"};
}

/// @brief Publish a valid field to the draft and return focus to its command.
void localization_panel::apply_field()
{
    if (field_)
    {
        if (!field_->apply(field_->text.value()))
        {
            return;
        }

        field_.reset();
        ensure_visible_ = true;
        focus_ = control_action{control_kind::localization, "edit"};
    }
}

/// @brief Leave ordinary workspace focus traversal to the shared shell.
bool localization_panel::keyboard(const input::event& event, bool matrix_focus, bool search_focus,
                                  bool field_focus, const editor_clipboard& clipboard)
{
    if (event.kind == input::event_kind::source_reset ||
        event.kind == input::event_kind::focus_lost)
    {
        control_ = shift_ = false;
        return false;
    }

    auto* text = field_         ? (field_focus ? &field_->text : nullptr)
                 : search_focus ? &search_
                                : nullptr;
    if (event.kind == input::event_kind::text_input)
    {
        if (text && event.control >= 32)
        {
            (void)text->append(static_cast<char32_t>(event.control));
            ensure_visible_ = true;
        }

        return text != nullptr;
    }

    if (event.device.kind != input::device_kind::keyboard ||
        event.kind != input::event_kind::control_changed)
    {
        return false;
    }

    const auto key = static_cast<input::key>(event.control);
    if (key == input::key::shift || key == input::key::control)
    {
        (key == input::key::shift ? shift_ : control_) = event.value.x != 0;
        return false;
    }

    // Tab still participates in the shell's focus order.
    if (key == input::key::tab || event.value.x == 0)
    {
        return false;
    }

    if (!field_ && current() && control_ && key == input::key::f)
    {
        focus_ = control_action{control_kind::localization, "search"};
        search_.select_all();
        return true;
    }

    if (field_key(key, text, search_focus, clipboard))
    {
        return true;
    }

    if (control_ && (key == input::key::s || key == input::key::z || key == input::key::y))
    {
        execute(key == input::key::s ? "save" : key == input::key::z ? "undo" : "redo");
        return true;
    }

    if (!matrix_focus)
    {
        return false;
    }

    if (key == input::key::enter)
    {
        execute("edit");
        return true;
    }

    if (key == input::key::left || key == input::key::right || key == input::key::up ||
        key == input::key::down)
    {
        navigate(key);
        return true;
    }

    return false;
}

/// @brief Keep private clipboard and caret behavior in the focused authoring field.
bool localization_panel::field_key(input::key key, input::text_entry* text, bool search_focus,
                                   const editor_clipboard& clipboard)
{
    if (field_ && key == input::key::escape)
    {
        execute("cancel");
        return true;
    }

    if (field_ && text && key == input::key::enter)
    {
        if (field_->multiline && !control_)
        {
            (void)field_->text.append(U'\n');
        }
        else
        {
            execute("apply");
        }

        return true;
    }

    if (text)
    {
        if (key == input::key::escape && search_focus)
        {
            search_.clear();
        }
        else if (field_ && field_->multiline && control_ && key == input::key::v)
        {
            const auto clip = clipboard.read ? clipboard.read() : std::nullopt;
            status_ = clip && text->replace_selection(*clip)
                          ? ""
                          : "Paste requires valid UTF-8 within the text limit";
        }
        else
        {
            (void)edit_field_key(*text, key, control_, shift_, clipboard, status_);
        }

        ensure_visible_ = true;
        return true;
    }

    return false;
}

/// @brief Route matrix navigation and committed text before the shared window input phase.
bool localization_panel::route(std::span<const input::event> events,
                               const std::optional<control_action>& focus,
                               const editor_clipboard& clipboard,
                               std::vector<input::event>& forwarded)
{
    const bool own_focus = focus && focus->kind == control_kind::localization;
    const bool matrix_focus = own_focus && focus->target.starts_with("cell/");
    const bool search_focus = own_focus && focus->target == "search";
    const bool field_focus = own_focus && focus->target == "field";
    if (!field_ && matrix_focus && focus->target != cell_id({selection_.locale, selection_.key}) &&
        std::ranges::any_of(events,
                            [](const auto& event)
                            {
                                if (event.device.kind != input::device_kind::keyboard ||
                                    event.kind != input::event_kind::control_changed ||
                                    event.value.x == 0)
                                {
                                    return false;
                                }

                                const auto key = static_cast<input::key>(event.control);
                                return key == input::key::enter || key == input::key::up ||
                                       key == input::key::down || key == input::key::left ||
                                       key == input::key::right;
                            }))
    {
        if (const auto action = commands_.find(focus->target); action != commands_.end())
        {
            action->second();
        }
    }

    for (const auto& event : events)
    {
        if (!keyboard(event, matrix_focus, search_focus,
                      field_focus || (focus_ && focus_->target == "field"), clipboard))
        {
            forwarded.push_back(event);
        }
    }

    return forwarded.size() != events.size();
}
} // namespace atlas::editor
