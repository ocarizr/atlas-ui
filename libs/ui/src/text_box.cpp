/** @file @brief Transactional scalar editing with owner-local history. */
#include <algorithm>
#include <atlas/ui/text_box.hpp>
#include <cmath>

namespace atlas::ui
{
namespace
{
/// @brief Preserve the same admission limits as the text command channel.
bool begin(input::text_entry& entry, std::string_view value, bool multiline)
{
    return entry.begin(value, 4096,
                       multiline ? input::text_lines::multiple : input::text_lines::single) ==
           input::text_status::ok;
}
} // namespace

/// @brief Both the placeholder and the initial value must obey the line policy.
bool valid_text_box(const text_box_options& options)
{
    input::text_entry probe;
    const auto& style = options.style;
    return begin(probe, options.value, options.multiline) &&
           begin(probe, options.placeholder, options.multiline) &&
           (!options.wrap || options.multiline) && !style.family.empty() &&
           !style.fallback.empty() &&
           probe.begin(style.family, 256, input::text_lines::single) == input::text_status::ok &&
           probe.begin(style.fallback) == input::text_status::ok && style.size >= 1 &&
           style.size <= 256 && style.weight >= 1 && style.weight <= 999 &&
           style.alignment <= paragraph_alignment::end &&
           std::ranges::all_of(style.color,
                               [](float channel)
                               {
                                   return channel >= 0 && channel <= 1;
                               });
}

/// @brief Seed both the transaction and the initial selection.
text_box::text_box(text_box_options options, std::shared_ptr<const std::string> font)
    : font_{std::move(font)}, options_{std::move(options)}
{
    (void)begin(draft_, options_.value, options_.multiline);
    saved_ = draft_;
}

/// @brief Hints never become clipboard or accessibility values.
std::string_view text_box::display() const
{
    const auto text = preedit_ ? preedit_->value() : draft_.value();
    return text.empty() ? std::string_view{options_.placeholder} : text;
}

/// @brief Keep the live draft untouched until the complete replacement fits.
bool text_box::compose(std::string_view value)
{
    if (!editable())
    {
        return false;
    }

    if (value.empty())
    {
        preedit_.reset();
        return true;
    }

    auto next = draft_;
    if (!next.replace_selection(value))
    {
        return false;
    }

    preedit_ = std::move(next);
    return true;
}

/// @brief A replacement is a single undo step, including a multi-scalar paste.
bool text_box::publish(input::text_entry next)
{
    preedit_.reset();
    if (next.value() != draft_.value())
    {
        if (undo_.size() == 64)
        {
            undo_.erase(undo_.begin());
        }

        undo_.push_back(std::move(draft_));
        redo_.clear();
        ++edits_;
    }

    draft_ = std::move(next);
    return true;
}

/// @brief Insert one verified Unicode scalar.
bool text_box::append(char32_t scalar)
{
    auto next = draft_;
    return editable() && next.append(scalar) && publish(std::move(next));
}

/// @brief Insert validated UTF-8 atomically.
bool text_box::insert(std::string_view value)
{
    auto next = draft_;
    return editable() && next.replace_selection(value) && publish(std::move(next));
}

/// @brief History captures the selection as well as the text.
void text_box::restore(bool redo)
{
    auto& source = redo ? redo_ : undo_;
    if (editable() && !source.empty())
    {
        (redo ? undo_ : redo_).push_back(std::move(draft_));
        draft_ = std::move(source.back());
        source.pop_back();
        ++edits_;
    }
}

/// @brief Ignore unconfirmed IME text when focus leaves.
void text_box::commit()
{
    preedit_.reset();
    if (editable() && saved_.value() != draft_.value())
    {
        saved_ = draft_;
        ++commits_;
    }
}

/// @brief Keyboard defaults consume editing keys before focus navigation.
bool text_box::key(input::key code, bool shift, bool control,
                   const input::text_clipboard& clipboard)
{
    using input::key;
    using input::text_motion;
    if (options_.disabled)
    {
        return false;
    }

    if (preedit_)
    {
        if (code == key::escape)
        {
            preedit_.reset();
        }

        return true;
    }

    if (control && shortcut(code, shift, clipboard))
    {
        return true;
    }

    switch (code)
    {
        case key::left:
            draft_.move(text_motion::left, shift);
            break;
        case key::right:
            draft_.move(text_motion::right, shift);
            break;
        case key::home:
            draft_.move(text_motion::start, shift);
            break;
        case key::end:
            draft_.move(text_motion::end, shift);
            break;
        case key::backspace:
        case key::erase:
            if (editable())
            {
                auto next = draft_;
                if (code == key::erase)
                {
                    next.erase();
                }
                else
                {
                    next.backspace();
                }

                publish(std::move(next));
            }
            break;
        case key::escape:
            if (draft_.value() != saved_.value())
            {
                ++edits_;
            }
            draft_ = saved_;
            undo_.clear();
            redo_.clear();
            break;
        case key::enter:
            if (options_.multiline && !control)
            {
                (void)insert("\n");
            }
            else
            {
                commit();
            }
            break;
        case key::space:
            break;
        default:
            return false;
    }

    return true;
}

/// @brief Clipboard transfer and history shortcuts operate on complete selections.
bool text_box::shortcut(input::key code, bool shift, const input::text_clipboard& clipboard)
{
    using input::key;
    switch (code)
    {
        case key::a:
            draft_.select_all();
            return true;
        case key::c:
        case key::x:
            if ((code == key::c || editable()) && !draft_.selection().empty() && clipboard.write &&
                clipboard.write(draft_.selection()) && code == key::x)
            {
                return insert({});
            }
            return true;
        case key::v:
            if (editable() && clipboard.read)
            {
                if (const auto value = clipboard.read())
                {
                    (void)insert(*value);
                }
            }
            return true;
        case key::z:
            restore(shift);
            return true;
        case key::y:
            restore(true);
            return true;
        default:
            break;
    }

    return false;
}
} // namespace atlas::ui
