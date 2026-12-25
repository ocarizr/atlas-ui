/** @file @brief Compose the editor panels and route input through an Atlas UI tree. */
#pragma once
#include "editor_view.hpp"
#include "input_adapter.hpp"
#include "panels.hpp"

namespace atlas::editor
{
/// @brief Keep authored panel captions readable when a nonessential swatch is absent.
inline ui::rgba chrome_color(const ui::palette& colors, std::string_view key)
{
    const auto slot = colors.try_find(key);
    const auto* value = slot ? colors.try_color(*slot) : nullptr;
    return value ? *value : ui::rgba{1, 1, 1, 1};
}

struct preview_caption; ///< Committed preview text and its clipped geometry.

/// @brief Named authored paint ranges prevent exchanging shell and tool contributions.
struct chrome_paint_sources
{
    std::span<const ui::paint_quad> shell; ///< Current shell, including alpha culling.
    std::span<const ui::paint_quad> tool;  ///< Current optional tool contribution.
};

/// @brief One main-thread panel layout and its input registrations.
class panel_scene
{
  public:
    /// @brief Build chrome and append the isolated preview before producing the render packet.
    panel_scene(const panel_plan& plan, ui::element_tree& preview, ui::layout_rect viewport,
                float scale, ui::layout_engine& layout, ui::paint_engine& paint,
                const diagnostics::services& sinks, std::optional<control_action> focus = {});

    [[nodiscard]] bool labels_ready() const noexcept
    {
        return labels_ready_;
    } ///< Every caption was accepted.

    /// @brief Borrow the immutable presentation packet.
    [[nodiscard]] const std::shared_ptr<const editor_frame>& packet() const noexcept;
    /// @brief Return actions after complete routing or nullopt on bridge overflow.
    [[nodiscard]] std::optional<std::vector<control_action>>
    dispatch(std::span<const input::event> events);

    [[nodiscard]] std::optional<std::span<const ui::input_event>>
    begin_input(std::span<const input::event> events); ///< Overflow leaves the session unopened.
    std::optional<std::vector<control_action>>
    finish_input();                      ///< Close after the drag domain releases its lease.
    ui::input_session& input() noexcept; ///< Checked domain participation, no ownership transfer.
    control_action destination(ui::element_handle target) const; ///< Resolve a native drop target.
    /// @brief Pick the frontmost painted preview element at a logical point.
    ui::element_handle pick_preview(ui::layout_point point) const;
    /// @brief Check whether a logical point belongs to the preview.
    bool in_preview(ui::layout_point point) const;
    void append_drag_message(
        editor_frame& frame) const; ///< Paint transient feedback using the retained atlas.
    std::optional<control_action> focused_action() const; ///< Bookmark a logical chrome command.
    bool recolor(std::shared_ptr<const ui::palette> palette, chrome_paint_sources sources,
                 ui::paint_engine& painter); ///< Reuse layout.

  private:
    bool labels_ready_ = false; ///< A rejected first frame can still expose its controls.
    /// @brief Compose the active preview between chrome surfaces and the Inspector.
    std::vector<preview_caption> append_preview(editor_frame& result, const panel_plan& plan,
                                                ui::element_tree& preview,
                                                ui::layout_engine& layout, ui::paint_engine& paint);
    /// @brief Shape captions and controls together and record the chrome glyph boundary.
    std::optional<std::size_t> append_labels(editor_frame& packet, const panel_plan& plan,
                                             std::span<const preview_caption> captions,
                                             const diagnostics::services& sinks);
    /// @brief Populate the chrome tree and its input registrations.
    void create_controls(const panel_plan& plan, ui::element_handle root);
    /// @brief Add theme-owned shallow bevels without changing hit regions or preview paint.
    void append_stone_edges(editor_frame& frame, const ui::palette& palette) const;
    std::vector<ui::layout_rect> stone_frames_; ///< Shared ribbon and dock edges.
    std::vector<ui::layout_rect> field_edges_;  ///< Smooth boundaries for workspace controls.
    void draw_focus_outline(const panel_plan& plan, ui::element_handle root); ///< Paint focus.
    std::vector<std::pair<ui::element_handle, ui::palette_slot>>
        colors_;                 ///< Resolved chrome slots.
    std::size_t tool_begin_ = 0; ///< Optional tool start.
    bool tool_visible_ = false;  ///< A tool owns the middle range even when transparent.
    std::vector<std::pair<std::size_t, std::size_t>>
        muted_labels_;           ///< Disabled glyph ranges relative to the text suffix.
    std::size_t text_begin_ = 0; ///< Chrome label suffix.
    std::shared_ptr<const ui::palette> palette_; ///< Exact chrome contract and previous colors.
    std::vector<std::pair<ui::element_handle, control_action>>
        destinations_;                    ///< Native transaction routing.
    std::vector<control_action> pending_; ///< Short-lived actions emitted by input handlers.
    std::vector<std::pair<ui::element_handle, control_action>>
        focus_targets_;                           ///< Current controls.
    std::optional<control_action> initial_focus_; ///< Restore the logical command after rebuilding.
    ui::element_tree tree_;                       ///< Main-thread chrome only.
    ui::input_session input_;                     ///< Control lifetime ends before the chrome tree.
    ui::element_snapshot source_;                 ///< Matching input state.
    ui::layout_snapshot geometry_;                ///< Frozen chrome geometry for hit testing.
    ui::paint_snapshot preview_paint_;            ///< Isolated paint order for Designer picking.
    std::size_t drag_label_start_ = 0;            ///< First printable character in the atlas.
    std::vector<float> drag_advances_;            ///< Hint glyph advances in DIPs.
    std::shared_ptr<const editor_frame> packet_;  ///< Retained by either thread.
    application::ui_input_batch input_bridge_{nullptr}; ///< Reusable normalized input scratch.
    float scale_;                                       ///< Physical pixels per logical DIP.
    std::uint64_t frame_ = 0;                           ///< Scoped to this chrome input lifetime.
};
} // namespace atlas::editor
