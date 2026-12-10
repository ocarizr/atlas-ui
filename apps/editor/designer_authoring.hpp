/** @file @brief Workspace-local interaction state for typed UI authoring. */
#pragma once
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>
#include <set>

namespace atlas::editor
{
/// @brief Own view-local Designer interactions separately from committed document history.
class designer_authoring
{
  public:
    /// @brief Arrange the built-in library inside its current dock.
    void append_library(panel_plan& plan, ui::layout_rect bounds, const document_session& session);
    /// @brief Arrange scrollable rows and their insertion targets.
    void append_hierarchy(panel_plan& plan, ui::layout_rect bounds,
                          const document_session& session);
    /// @brief Arrange fields applicable to the current authored selection.
    void append_inspector(panel_plan& plan, ui::layout_rect bounds, const document_session& session,
                          std::optional<ui::layout_geometry> resolved);
    /// @brief Handle a Designer action and report whether it was consumed.
    bool execute(const control_action& action, document_session& session, std::string& status);
    /// @brief Route one validated typed drop to the session.
    bool drop(const control_action& target, const ui::drop_request& request,
              document_session& session, std::string& status);
    /// @brief Keep text drafts and hierarchy scrolling local to the Designer.
    bool input(std::span<const input::event> events, std::vector<input::event>& forwarded,
               document_session& session, ui::layout_rect hierarchy, float scale,
               std::string& status);
    /// @brief Synchronize the active owner and reveal a new selection.
    void observe(const document_session& session);
    /// @brief Cancel transient interactions on workspace exit.
    void leave();

  private:
    /// @brief Dispatch commands defined by Designer controls.
    void execute_command(std::string_view target, document_session& session, std::string& status);
    /// @brief Publish a complete draft against its captured revision.
    void commit_field(document_session& session, std::string& status);
    /// @brief Capture a field’s display value for editing.
    void begin_field(const document_session& session, std::string_view field);
    /// @brief Reveal the selected element’s ancestry.
    void expand_selection(const document_session& session);

    /// @brief Identity of the document owning this view state.
    std::uint64_t owner_ = 0;
    /// @brief Stable IDs of collapsed containers.
    std::set<std::string, std::less<>> collapsed_;
    /// @brief Last primary selection used to reveal ancestors.
    std::string seen_selection_;
    /// @brief Committed hierarchy filter.
    std::string search_;
    /// @brief First visible hierarchy row.
    std::size_t offset_ = 0;
    /// @brief Current hierarchy capacity in rows.
    std::size_t rows_ = 1;
    /// @brief The next container choice wraps the primary selection.
    bool wrap_ = false;
    /// @brief Keep additional selection IDs while choosing rows.
    bool multi_select_ = false;
    /// @brief Additional elements included in shared field edits.
    std::vector<std::string> selected_ids_;
    /// @brief Source ID for keyboard hierarchy movement.
    std::string moving_;
    /// @brief Active group of Inspector fields.
    std::string section_ = "Layout";
    /// @brief First field shown in a long group.
    std::size_t inspector_offset_ = 0;
    /// @brief Bounded single-line field or filter draft.
    input::text_entry draft_{256};
    /// @brief Active field identity or search command.
    std::string editing_;
    /// @brief Primary target captured before editing.
    std::string edit_target_;
    /// @brief Document revision captured before editing.
    std::uint64_t edit_revision_ = 0;
    /// @brief Replace the initial value on the first committed scalar.
    bool replace_on_typing_ = false;
};
} // namespace atlas::editor
