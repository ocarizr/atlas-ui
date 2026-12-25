/**
 * @file
 * @brief Localized text snapshots and explicit owner-side layout metric publication.
 */
#pragma once
#include <atlas/localization/context.hpp>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui_text/text_layout.hpp>

namespace atlas::ui_text
{
/// @brief Retained text, provenance and glyph metrics from one successful refresh.
struct localized_layout
{
    localization::resolved_text content; ///< Owned UTF-8 and translation direction.
    text_layout layout;                  ///< Owned shaped glyphs and logical size.
};

/// @brief Refresh only on locale/reload/count changes; no per-frame parsing or subscriptions.
class localized_label
{
  public:
    using created =
        result<std::unique_ptr<localized_label>, text_error>; ///< Complete subscribed label.
    using update_result =
        result<void, text_error>; ///< Checked refresh preserving the previous snapshot.
    static created
    create(localization::context& source, localization::message_key key, text_request font = {},
           std::optional<double> count = {},
           diagnostics::services sinks = {}) noexcept; ///< Capture font family ownership.
    ~localized_label(); ///< Disconnect before releasing private label state.
    localized_label(const localized_label&) = delete; ///< One label owns its change subscription.
    localized_label& operator=(const localized_label&) = delete; ///< No aliased mutable output.
    /// @brief Retain the last valid shape independently of source and label lifetimes.
    [[nodiscard]] std::shared_ptr<const localized_layout> snapshot() const noexcept;
    /// @brief Shape a candidate count using an explicitly live source context.
    update_result set_count(localization::context& source, std::optional<double> count) noexcept;
    update_result
    refresh(localization::context& source) noexcept; ///< Retry a failed automatic shape refresh.
    /// @brief Publish natural dimensions through normal owner-side layout invalidation.
    update_result apply_metrics(ui::element_tree& tree, ui::element_handle target) const;

  private:
    localized_label() = default;         ///< Publish only after resolving, shaping and subscribing.
    struct impl;                         ///< Owned font family, current shape and owner guard.
    std::shared_ptr<impl> state_;        ///< Callback temporarily retains state during refresh.
    localization::subscription changes_; ///< Destroyed before state; never retains source context.
};
} // namespace atlas::ui_text
