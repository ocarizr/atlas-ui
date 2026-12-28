/** @file @brief Attach editable state to exact input generations. */
#include "input_state.hpp"

namespace atlas::ui
{
/// @brief Replace the notification sink only between input frames.
frame_status
input_session::observe_text(std::function<void(element_handle, std::string_view, bool)> observer)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    impl_->text_observer = std::move(observer);
    return {};
}

/// @brief Reject invalid defaults before changing focus policy or current text.
frame_status input_session::configure_text_box(element_handle target,
                                               const text_box_options& options,
                                               std::shared_ptr<const std::string> font)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    auto* binding = impl_->find(target);
    if (!binding || binding->retiring || binding->field || !valid_text_box(options))
    {
        return {frame_errc::invalid_request};
    }

    binding->field = std::make_shared<text_box>(options, std::move(font));
    binding->options.focusable = true;
    binding->options.enabled &= !options.disabled;
    return {};
}

/// @brief Only active owner-side generations can expose a draft.
const text_box* input_session::find_text_box(element_handle target) const
{
    if (!impl_ || !impl_->check() || !impl_->tree.contains(target))
    {
        return nullptr;
    }

    const auto* binding = impl_->find(target);
    return binding && !binding->retiring && !binding->ended ? binding->field.get() : nullptr;
}

/// @brief Stage text commands before publishing their corresponding selection and history.
bool input_session::impl::process_text(input_event raw)
{
    auto* binding = find(focus_target);
    if (!binding || !binding->field || !eligible(focus_target))
    {
        return false;
    }

    auto& field = *binding->field;
    auto next = field;
    if (raw.kind == input_kind::text_input)
    {
        if (!next.append(static_cast<char32_t>(raw.key)))
        {
            return true;
        }
    }
    else if (raw.kind != input_kind::key_down || raw.key > 65535 ||
             !next.key(static_cast<input::key>(raw.key), focus_shift, text_control, clipboard))
    {
        return false;
    }

    if (next.edits() != field.edits() &&
        !tree.commands().set(focus_target, property::text,
                             std::make_shared<const std::string>(next.entry().value()), 1))
    {
        reject(frame_errc::capacity_exceeded);
        return true;
    }

    const bool changed = next.edits() != field.edits();
    const bool committed = next.commits() != field.commits();
    field = std::move(next);
    if (text_observer && (changed || committed))
    {
        text_observer(focus_target, field.entry().value(), committed);
    }

    return true;
}
} // namespace atlas::ui
