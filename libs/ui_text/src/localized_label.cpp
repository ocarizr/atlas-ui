/** @file @brief Cleanup-safe localization bridge into native glyph and retained metric updates. */
#include <atlas/diagnostics/services.hpp>
#include <atlas/ui_text/localized_label.hpp>
#include <new>
#include <thread>

namespace atlas::ui_text
{
/// @brief Context and label callbacks run on the same owner; retained outputs remain immutable.
struct localized_label::impl
{
    localization::message_key key; ///< Pre-resolved key in the subscribed context.
    text_request options;          ///< Text, locale and direction are replaced during refresh.
    std::string family;            ///< Own the font family instead of borrowing caller storage.
    std::optional<double> count;   ///< Last successfully shaped count.
    diagnostics::services sinks;   ///< Shared optional diagnostic destinations.
    std::thread::id owner = std::this_thread::get_id(); ///< UI mutation affinity.
    std::shared_ptr<const localized_layout> current;    ///< Last complete publication.

    /// @brief Reject API use from workers before reading published state.
    bool on_owner() const noexcept
    {
        return owner == std::this_thread::get_id();
    }

    /// @brief All native work and allocation precedes the shape/count publication.
    update_result update(localization::context& source, std::optional<double> next) noexcept
    {
        if (!on_owner())
        {
            return update_result::failure(text_error{text_errc::owner, "update localized label"});
        }

        diagnostics::operation_measurement scope{sinks, {"ui.text.localize", "ui.text.cpu"}};
        auto resolved = source.resolve(key, next);
        if (const auto* error = resolved.error_if())
        {
            scope.fail();
            return update_result::failure(text_error{text_errc::localization,
                                                     "resolve localized label",
                                                     static_cast<std::int32_t>(error->code)});
        }

        auto request = options;
        const auto& content = *resolved.value_if();
        request.text = content.text;
        request.locale = content.locale;
        request.family = family;
        request.right_to_left = content.direction == localization::text_direction::right_to_left;
        auto layout = shape(request, sinks);
        if (const auto* error = layout.error_if())
        {
            scope.fail();
            return update_result::failure(*error);
        }

        current = std::make_shared<const localized_layout>(
            localized_layout{std::move(*resolved.value_if()), std::move(*layout.value_if())});
        count = next;
        return update_result::success();
    }
};

/// @brief Subscribe only after shaping the initial snapshot successfully.
localized_label::created localized_label::create(localization::context& source,
                                                 localization::message_key key, text_request font,
                                                 std::optional<double> count,
                                                 diagnostics::services sinks) noexcept
{
    std::unique_ptr<localized_label> label{new (std::nothrow) localized_label};
    if (!label)
    {
        return created::failure(text_error{text_errc::storage, "allocate localized label"});
    }

    auto state = std::make_shared<impl>();
    state->key = key;
    state->options = font;
    state->family = font.family;
    state->sinks = std::move(sinks);
    state->options.text = {};
    state->options.locale = {};
    state->options.family = {};
    const auto refreshed = state->update(source, count);
    if (const auto* error = refreshed.error_if())
    {
        return created::failure(*error);
    }

    auto token = source.observe(
        [weak = std::weak_ptr<impl>{state}, &source](auto) noexcept
        {
            const auto live = weak.lock();
            return !live || live->update(source, live->count).has_value();
        });
    if (const auto* error = token.error_if())
    {
        return created::failure(text_error{text_errc::localization, "subscribe localized label",
                                           static_cast<std::int32_t>(error->code)});
    }

    label->state_ = std::move(state);
    label->changes_ = std::move(*token.value_if());
    return created::success(std::move(label));
}

/// @brief Token destruction cancels later notifications before private state is released.
localized_label::~localized_label() = default;

/// @brief Non-owner reads return no snapshot.
std::shared_ptr<const localized_layout> localized_label::snapshot() const noexcept
{
    return state_->on_owner() ? state_->current : nullptr;
}

/// @brief Count changes follow the same failure-safe refresh path as language notifications.
localized_label::update_result localized_label::set_count(localization::context& source,
                                                          std::optional<double> count) noexcept
{
    return state_->update(source, count);
}

/// @brief Retry a failed automatic refresh on the owner.
localized_label::update_result localized_label::refresh(localization::context& source) noexcept
{
    if (!state_->on_owner())
    {
        return update_result::failure(text_error{text_errc::owner, "refresh localized label"});
    }

    return state_->update(source, state_->count);
}

/// @brief Preserve authored constraints, margins and ordering while updating natural dimensions.
localized_label::update_result localized_label::apply_metrics(ui::element_tree& tree,
                                                              ui::element_handle target) const
{
    if (!state_->on_owner())
    {
        return update_result::failure(text_error{text_errc::owner, "apply localized metrics"});
    }

    auto style = tree.layout(target);
    style.intrinsic = state_->current->layout.size;
    tree.set_layout(target, style);
    return update_result::success();
}
} // namespace atlas::ui_text
