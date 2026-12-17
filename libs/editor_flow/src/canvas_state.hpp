/** @file @brief Graph canvas input state shared by routing and presentation. */
#pragma once
#include <atlas/editor_flow/canvas.hpp>
#include <map>

namespace atlas::editor_flow
{
/// @brief Input callbacks collect value-only intents; authoring mutation happens after dispatch.
struct canvas_intent
{
    item_ref item;       ///< Empty item refers to background panning.
    ui::event_kind kind; ///< Down/move/up/cancel vocabulary.
    point position;      ///< Logical view-space pointer position.
};

/// @brief Hit geometry retained from the same frame as the painted graph.
struct canvas_hit
{
    item_ref item;          ///< Stable item represented by this hit region.
    ui::layout_rect bounds; ///< Clipped host coordinates.
};

/// @brief One persistent input tree owns stable node registrations across repaint.
class canvas::impl
{
  public:
    impl(workspace& source, diagnostics::services destinations,
         std::shared_ptr<std::pmr::memory_resource> memory); ///< Allocate bounded tree services.
    ui::element_handle create(item_ref item);                ///< Bind one graph gesture handler.
    void rect(ui::element_handle node, ui::layout_rect area, std::array<float, 4> color,
              std::int32_t layer = 0); ///< Update a standard Atlas canvas child.
    void connections();                ///< Build clipped elbow links behind nodes.
    /// @brief Draw one rectangle using the reused graph decorations.
    void draw(std::size_t& used, ui::layout_rect area, const std::array<float, 4>& color,
              std::int32_t layer);
    /// @brief Draw a line and register its route hit geometry.
    void segment(std::size_t& used, point a, point b, const std::array<float, 4>& color,
                 const item_ref& item);
    /// @brief Lay out one route and report its caption hit geometry.
    canvas_hit route_edge(const ui_content::flow_transition& route, std::size_t lane, bool active,
                          std::size_t& used);
    /// @brief Store the clipped label for host text rendering.
    void label(item_ref item, std::string text, ui::layout_rect area);
    /// @brief Commit an eligible drop after input dispatch.
    void drop_connection(std::string_view from, point release);
    /// @brief Choose a node, edge, background or connector gesture.
    void begin(const canvas_intent& command, bool extend, bool pan);
    bool apply(std::span<const canvas_intent> commands, bool extend,
               bool pan);                            ///< Outside dispatch.
    workspace& tool;                                 ///< Borrowed history owner.
    diagnostics::services sinks;                     ///< Optional capture/logging.
    std::vector<canvas_intent> pending;              ///< One bounded input batch.
    ui::element_tree tree;                           ///< Persistent logical graph nodes.
    ui::input_session input;                         ///< Destroy before the tree and pending queue.
    ui::element_handle root;                         ///< Viewport-clipped background.
    std::map<std::string, ui::element_handle> nodes; ///< Stable screen ID to live UI node.
    std::vector<ui::element_handle> edges;           ///< Reused line-segment leaves.
    std::vector<canvas_label> labels;                ///< Current host text geometry.
    std::vector<canvas_hit> screen_areas;            ///< Clipped node bodies.
    std::vector<canvas_hit> ports;                   ///< Clipped outgoing sockets.
    std::vector<canvas_hit> route_areas;             ///< Clipped edge chips and segments.
    ui::element_snapshot source;                     ///< Matching immutable hit-test snapshot.
    ui::layout_snapshot geometry;                    ///< Matching immutable geometry.
    ui::layout_rect bounds{};                        ///< Viewport in logical DIPs.
    canvas_colors colors;                            ///< Current host chrome palette.
    std::uint64_t frame = 0;                         ///< Increasing Atlas input frame.
    std::optional<point> origin;                     ///< View-space pointer at gesture start.
    point last{};                                    ///< Previous background pan coordinate.
    bool moving = false;                             ///< Gesture owns one pending node edit.
    bool panning = false;                            ///< View-only gesture.
    std::string connecting;                          ///< Captured outgoing screen.
    std::uint64_t connection_revision = 0;           ///< Reject stale drops after edits or undo.
};

/// @brief Resolve the topmost item at a view-space point.
[[nodiscard]] const canvas_hit* hit(std::span<const canvas_hit> areas, point location);
/// @brief Translate to the viewport origin and intersect with its bounds.
[[nodiscard]] ui::layout_rect clipped(ui::layout_rect area, ui::layout_rect viewport);
} // namespace atlas::editor_flow
