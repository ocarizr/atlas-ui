/**
 * @file
 * @brief Reusable Atlas graph surface with captured node gestures and clipped connections.
 */
#pragma once
#include <atlas/editor_flow/workspace.hpp>
#include <atlas/ui/paint_engine.hpp>

namespace atlas::editor_flow
{
/// @brief Value-only label geometry for host text rendering.
struct canvas_label
{
    item_ref item;          ///< Stable node identity.
    std::string text;       ///< Display caption independent of identity.
    ui::layout_rect bounds; ///< Clipped logical view geometry.
};

/// @brief Host chrome colors shared by the graph and its surrounding workspace.
struct canvas_colors
{
    /// @brief Background of the clipped graph.
    std::array<float, 4> background{0.035F, 0.05F, 0.07F, 1};
    /// @brief Node and route chip fill.
    std::array<float, 4> surface{0.12F, 0.20F, 0.29F, 1};
    /// @brief Sockets and selected graph items.
    std::array<float, 4> accent{0.32F, 0.55F, 0.72F, 1};
    /// @brief Unselected route strokes.
    std::array<float, 4> muted{0.45F, 0.49F, 0.54F, 1};
};

/// @brief Persistent Atlas input registrations survive repaint and viewport changes.
class canvas
{
  public:
    explicit canvas(
        workspace& tool, diagnostics::services sinks = {},
        std::shared_ptr<std::pmr::memory_resource> memory = {}); ///< Borrow one history tool.
    ~canvas();                                 ///< Release handlers before the borrowed workspace.
    canvas(const canvas&) = delete;            ///< Unique capture owner.
    canvas& operator=(const canvas&) = delete; ///< No shared mutable input state.
    /// @brief Repaint using the host layout and paint services.
    [[nodiscard]] ui::paint_snapshot arrange(ui::layout_rect bounds, ui::layout_engine& layout,
                                             ui::paint_engine& paint,
                                             const canvas_colors& colors = {});
    [[nodiscard]] bool
    process(std::span<const ui::input_event> events, bool extend = false,
            bool pan = false); ///< Dispatch then apply gesture commands outside Atlas callbacks.
    [[nodiscard]] std::span<const canvas_label> labels() const; ///< Current clipped labels.
    void cancel_gesture(); ///< Retire a captured edit on Escape or workspace deactivation.
  private:
    class impl;                  ///< Portable tree, input lifetime and pending gesture values.
    std::unique_ptr<impl> impl_; ///< No native SDK or graphics objects.
};
} // namespace atlas::editor_flow
