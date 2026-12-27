/** @file @brief Owner-scoped widget accessibility inspection and focus replay. */
#pragma once
#include "panels.hpp"
#include <map>

namespace atlas::editor
{
/// @brief Inspect a private widget instance through the runtime input and semantic APIs.
class accessibility_workspace
{
  public:
    /// @brief Discard commands and observations when the widget or its preview is replaced.
    bool observe(document_session& document);
    void clear() noexcept; ///< Release the independent widget and retire its interaction state.
    /// @brief Refresh the semantic tree using the current widget viewport.
    bool capture(
        document_session& document, ui::layout_engine& layout, ui::layout_rect viewport,
        const std::function<std::optional<localization::resolved_text>(std::string_view)>& resolve);
    /// @brief Apply an inspection-only command or change the authored selection.
    bool execute(std::string_view command, document_session& document,
                 const diagnostics::services& diagnostics);
    std::optional<control_action> take_focus(); ///< Move from a check to its result or correction.
    bool editing() const noexcept; ///< Whether the staged fields occupy the semantic Inspector.
    /// @brief Consume navigation keys and keep normal editor commands outside the walkthrough.
    bool route(std::span<const input::event> events, std::vector<input::event>& forwarded);
    void append_toolbar(panel_plan& plan, ui::layout_rect area) const; ///< Workspace commands.
    /// @brief Lay out the semantic hierarchy in reading order.
    void append_tree(panel_plan& plan, ui::layout_rect area, std::string_view selection);
    /// @brief Show the current check scope, results and selected correction.
    void append_findings(panel_plan& plan, ui::layout_rect area);
    /// @brief Draw optional labels and follow the walkthrough's focus.
    void append_preview(panel_plan& plan, ui::layout_rect annotation,
                        const document_session& document) const;
    /// @brief Render the focus history and supported semantic replay commands.
    void append_walkthrough(panel_plan& plan, ui::layout_rect area,
                            const document_session& document) const;
    /// @brief Expose both views of the Inspector at the default window size.
    void append_inspector_tabs(panel_plan& plan, ui::layout_rect area) const;
    /// @brief Add runtime semantics above the existing staged Inspector controls.
    void append_summary(panel_plan& plan, ui::layout_rect area,
                        const document_session& document) const;
    bool walking() const noexcept; ///< Whether navigation keys currently belong to the widget.

  private:
    /// @brief A runtime semantic node linked to the authored owner.
    struct semantic_row
    {
        accessibility::node node; ///< Runtime projection, including the nearest semantic parent.
        std::string element;      ///< Authored owner used for source selection.
        std::size_t depth = 0;    ///< Depth in the semantic tree.
    };

    /// @brief An owner-local diagnostic with a concrete correction.
    struct finding
    {
        std::string element;    ///< Authored selection target.
        std::string issue;      ///< Check outcome.
        std::string correction; ///< Action the author can take.
        std::string field{};    ///< Related staged field, if the Inspector can fix the finding.
    };

    /// @brief Evaluate the captured widget and record its actionable findings.
    void check(const document_session& document, const diagnostics::services& diagnostics);
    /// @brief Select a current finding and reveal its staged correction.
    void select_finding(std::string_view index, document_session& document);
    /// @brief Discard navigation observations and restore editing.
    void end_walkthrough() noexcept;
    /// @brief Feed only the admitted navigation packets to the private input session.
    bool replay(ui::input_session& input);
    /// @brief Check navigation only after the private widget has opened its input frame.
    bool inspect_navigation(ui::input_session& input, document_session& document);
    /// @brief Record a transition while retaining a bounded path.
    void record_focus(ui::element_handle focused);
    /// @brief Latest semantic tree ordered for the workspace.
    std::vector<semantic_row> semantics_;
    /// @brief Results scoped to the inspected revision.
    std::vector<finding> findings_;
    /// @brief Finding whose correction is shown.
    std::optional<std::size_t> selected_finding_;
    /// @brief One-shot focus target for the next chrome frame.
    std::optional<control_action> focus_;
    /// @brief Independent instance owned by this workspace.
    std::unique_ptr<ui_content::instance> widget_;
    /// @brief Navigation packets to replay on the next private frame.
    std::vector<ui::input_event> packets_;
    /// @brief Recent authored focus transitions.
    std::vector<std::string> path_;
    /// @brief Authored sources with unavailable explicit destinations.
    std::vector<std::string> unreachable_;
    /// @brief Owner-local text resolution provenance.
    std::map<std::string, std::string, std::less<>> locales_;
    /// @brief Last recorded focus in the private instance.
    ui::element_handle focused_{};
    /// @brief Live preview generation used to invalidate capture.
    ui::element_handle preview_root_{};
    /// @brief Current authored document owner.
    std::uint64_t owner_ = 0;
    /// @brief Accepted authored revision during capture.
    std::uint64_t revision_ = 0;
    /// @brief Private input frame counter, following setup frames.
    std::uint64_t frame_ = 2;
    /// @brief First visible semantic row.
    std::size_t tree_offset_ = 0;
    /// @brief First visible finding.
    std::size_t findings_offset_ = 0;
    /// @brief Whether the current revision has been checked.
    bool checked_ = false;
    /// @brief Whether replay owns keyboard navigation.
    bool walking_ = false;
    /// @brief Whether the Inspector shows editable descriptor fields.
    bool editing_ = false;
    /// @brief Whether the user requested preview labels.
    bool overlay_ = false;
    /// @brief Whether keyboard navigation entered the widget.
    bool has_tab_entry_ = false;
};
} // namespace atlas::editor
