/** @file @brief Workspace-local interaction state for typed UI authoring. */
#pragma once
#include "editor_clipboard.hpp"
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>
#include <map>
#include <set>

namespace atlas::editor
{
inline constexpr std::string_view widget_payload =
    "atlas.editor.widget"; ///< Stable project widget offer type.

/// @brief Own view-local Designer interactions separately from committed document history.
class designer_authoring
{
  public:
    /// @brief Arrange the built-in library inside its current dock.
    void append_library(panel_plan& plan, ui::layout_rect bounds, const document_session& session,
                        std::span<const assets::asset_record> records);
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
    std::string
    describe_drop(const control_action& target, const ui::drag_payload& payload,
                  const document_session& session) const; ///< Preview policy without editing.
    /// @brief Keep text drafts and hierarchy scrolling local to the Designer.
    bool input(std::span<const input::event> events, std::vector<input::event>& forwarded,
               document_session& session, ui::layout_rect hierarchy, float scale,
               std::string& status);
    /// @brief Synchronize the active owner and reveal a new selection.
    void observe(const document_session& session);
    /// @brief Cancel transient interactions on workspace exit.
    void leave();

    /// @brief Reserve the Inspector for binding controls while choosing a source.
    [[nodiscard]] bool has_binding_picker() const noexcept
    {
        return binding_property_.has_value();
    }

    void bind_clipboard(editor_clipboard clipboard); ///< Replace the draft clipboard transport.

  private:
    /// @brief Attach the same hierarchy policy used to validate a released drop.
    static void configure_drop(control& target, const document_session& session);
    /// @brief Dispatch commands defined by Designer controls.
    void execute_command(std::string_view target, document_session& session, std::string& status);
    bool
    execute_library_command(std::string_view target, document_session& session,
                            std::string& status); ///< Handle library browsing and asset placement.
    /// @brief Publish a complete draft against its captured revision.
    void commit_field(document_session& session, std::string& status);
    /// @brief Apply typed input to the preview without publishing a document edit.
    void commit_preview_value(document_session& session, std::string& status);
    /// @brief Capture a field’s display value for editing.
    void begin_field(const document_session& session, std::string_view field, std::string& status);
    /// @brief Show the selected property binding and compatible sources.
    void append_binding_picker(panel_plan& plan, ui::layout_rect bounds,
                               const document_session& session);
    /// @brief Compose editable properties for the active Inspector group.
    void append_fields(panel_plan& plan, ui::layout_rect bounds, const document_session& session,
                       std::optional<ui::layout_geometry> resolved);
    /// @brief Compose visibility and its binding action in one property row.
    void append_visibility(panel_plan& plan, ui::layout_rect row, const ui_content::element& node);
    /// @brief Handle an explicit binding edit or source selection.
    bool binding_command(std::string_view target, document_session& session, std::string& status);
    /// @brief Return the scalar adapter for an Inspector field.
    [[nodiscard]] static std::optional<ui::property> bindable(std::string_view field_name);
    /// @brief Find the authored source for a scalar target.
    [[nodiscard]] static const ui_content::property_binding* bound(const ui_content::element& node,
                                                                   ui::property property);
    /// @brief Reveal the selected element’s ancestry.
    void expand_selection(const document_session& session);
    void append_widget_library(
        panel_plan& plan, ui::layout_rect bounds, const document_session& session,
        std::span<const assets::asset_record> records); ///< List current project widget sources.
    bool place_widget(
        assets::asset_ref reference, std::string_view parent, document_session& session,
        std::string& status); ///< Use the current library choice in the placement transaction.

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
    std::optional<ui::property> binding_property_; ///< Property whose source is being selected.
    bool binding_preview_ = false;                 ///< Temporary value view for the bound Field.
    std::string binding_context_;                  ///< Chosen model context in the picker.
    std::size_t binding_page_ = 0;                 ///< Page of eligible contexts or Fields.
    /// @brief Bounded single-line field or filter draft.
    input::text_entry draft_ = input::text_entry::bounded<256>();
    /// @brief Active field identity or search command.
    std::string editing_;
    /// @brief Primary target captured before editing.
    std::string edit_target_;
    /// @brief Document revision captured before editing.
    std::uint64_t edit_revision_ = 0;
    editor_clipboard clipboard_;   ///< Native or injected clipboard service.
    bool shift_ = false;           ///< Extend selection for held Shift.
    bool control_ = false;         ///< Enable clipboard shortcuts for held Control.
    bool project_widgets_ = false; ///< Project library is selected instead of built-in presets.
    std::size_t widget_page_ = 0;  ///< Current group of project widget sources.
    std::size_t builtin_page_ = 0; ///< Built-in choices which fit the compact library dock.
    std::map<assets::asset_ref, std::string>
        widget_names_; ///< Source labels on the current library page.
};
} // namespace atlas::editor
