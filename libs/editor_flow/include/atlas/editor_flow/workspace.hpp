/**
 * @file
 * @brief Transactional graph editing and transient viewport gestures on one owner.
 */
#pragma once
#include <atlas/editor_flow/session.hpp>
#include <optional>

namespace atlas::editor_flow
{
/// @brief Finite graph/view coordinates independent of platform pixels.
struct point
{
    double x = 0;                                  ///< Horizontal coordinate.
    double y = 0;                                  ///< Vertical coordinate.
    bool operator==(const point&) const = default; ///< Exact transform comparison.
};

/// @brief Reusable tool state borrows a history owner; cheap gestures never spawn CPU jobs.
class workspace
{
  public:
    /// @brief Borrow one session and optionally inject a deterministic identity scope.
    explicit workspace(session& owner, const std::string& identity_scope = {});
    [[nodiscard]] session& edit() const;             ///< Enforce the session's thread affinity.
    bool select(item_ref item, bool extend = false); ///< Transient bounded multi-selection.
    [[nodiscard]] std::vector<item_ref> selection() const;    ///< Prune removed items after undo.
    [[nodiscard]] point position(const item_ref& item) const; ///< Include uncommitted drag delta.
    bool begin_move();                  ///< Capture selected layout and exact authored revision.
    bool move_by(point delta);          ///< Replace graph-space displacement from gesture origin.
    bool end_move(bool cancel = false); ///< One revision on release, none on cancel.
    bool pan(point delta);              ///< View-only movement does not dirty the document.
    bool zoom_at(double factor, point anchor);      ///< Keep the anchor's graph coordinate fixed.
    bool fit(point viewport);                       ///< Center screen geometry without an edit.
    [[nodiscard]] point to_graph(point view) const; ///< Inverse view transform.
    [[nodiscard]] point to_view(point graph) const; ///< Forward view transform.
    [[nodiscard]] double zoom() const;              ///< Bounded scale from 0.25 to 4.
    [[nodiscard]] std::string allocate_id(std::string_view prefix); ///< Never recycle tool IDs.
    [[nodiscard]] std::string caption(const item_ref& item) const;  ///< Effective display label.
    bool add_region(ui_content::flow_region region); ///< Add an editable region declaration.
    bool add_screen(ui_content::flow_screen screen, point at,
                    std::string label = {});         ///< Reject incompatible asset kinds.
    bool connect(ui_content::flow_transition route); ///< Stable ID, same-region permissions.
    bool connect_screens(std::string_view from, std::string_view to); ///< Default typed route.
    bool rekey_screen(std::string_view id, std::string key);   ///< Unassociated draft screen only.
    bool update_region(ui_content::flow_region region);        ///< Preserve region identity.
    bool update_screen(ui_content::flow_screen screen);        ///< Preserve node identity.
    bool update_transition(ui_content::flow_transition route); ///< Preserve route identity.
    bool rename(item_ref item, std::string label); ///< Captions never rename references.
    bool erase_selection(); ///< Remove selected declarations and dependent links atomically.
    /// @brief Only outgoing permissions, in authored order.
    [[nodiscard]] std::vector<ui_content::flow_transition> routes(std::string_view source) const;

  private:
    session& owner_;                 ///< Single coordinator owner.
    std::vector<item_ref> selected_; ///< Transient selection is not an edit history stream.
    point pan_{};                    ///< Graph origin in view coordinates.
    double zoom_ = 1;                ///< Finite bounded scale.
    point delta_{};                  ///< Pending graph-space displacement.
    std::uint64_t gesture_ = 0;      ///< Exact source revision, zero when idle.
    std::string identity_scope_;     ///< Unique across independent authoring sessions.
    std::uint64_t next_ = 1;         ///< Monotonic tool-local identity sequence.
};

/// @brief Operations taking an explicit destination.
[[nodiscard]] bool targets_screen(ui_content::flow_operation operation);
/// @brief Short human-readable operation vocabulary shared by graph and Inspector.
[[nodiscard]] std::string_view operation_name(ui_content::flow_operation operation);
} // namespace atlas::editor_flow
