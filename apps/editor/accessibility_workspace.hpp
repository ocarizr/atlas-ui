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
    void capture(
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
    void append_tree(panel_plan& plan, ui::layout_rect area, std::string_view selection);
    void append_findings(panel_plan& plan, ui::layout_rect area);
    void append_preview(panel_plan& plan, const document_session& document) const;
    void append_walkthrough(panel_plan& plan, ui::layout_rect area,
                            const document_session& document) const;
    void append_inspector_tabs(panel_plan& plan, ui::layout_rect area) const;
    /// @brief Add runtime semantics above the existing staged Inspector controls.
    void append_summary(panel_plan& plan, ui::layout_rect area,
                        const document_session& document) const;
    bool walking() const noexcept; ///< Whether navigation keys currently belong to the widget.

  private:
    struct semantic_row
    {
        accessibility::node node; ///< Runtime projection, including the nearest semantic parent.
        std::string element;      ///< Authored owner used for source selection.
        std::size_t depth = 0;    ///< Depth in the semantic tree.
    };

    struct finding
    {
        std::string element;    ///< Authored selection target.
        std::string issue;      ///< Check outcome.
        std::string correction; ///< Action the author can take.
        std::string field{};    ///< Related staged field, if the Inspector can fix the finding.
    };

    void check(const document_session& document, const diagnostics::services& diagnostics);
    void end_walkthrough() noexcept;
    void replay(ui::input_session& input);
    void record_focus(ui::element_handle focused);
    std::vector<semantic_row> semantics_;
    std::vector<finding> findings_;
    std::optional<std::size_t> selected_finding_;
    std::optional<control_action> focus_;
    std::unique_ptr<ui_content::instance> widget_;
    std::vector<ui::input_event> packets_;
    std::vector<std::string> path_;
    std::vector<std::string> unreachable_;
    std::map<std::string, std::string, std::less<>> locales_;
    ui::element_handle focused_{};
    ui::element_handle preview_root_{};
    std::uint64_t owner_ = 0;
    std::uint64_t revision_ = 0;
    std::uint64_t frame_ = 2;
    std::size_t tree_offset_ = 0;
    std::size_t findings_offset_ = 0;
    bool checked_ = false;
    bool walking_ = false;
    bool editing_ = false;
    bool overlay_ = false;
    bool has_tab_entry_ = false;
};
} // namespace atlas::editor
