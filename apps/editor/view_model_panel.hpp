/** @file @brief ViewModel source workspace and Designer dock. */
#pragma once
#include "asset_repository.hpp"
#include "panels.hpp"
#include "view_model_document.hpp"
#include <atlas/input/text_entry.hpp>
#include <map>

namespace atlas::editor
{
/// @brief Own schema drafts independently of UI selection, previews and project metadata.
class view_model_panel
{
  public:
    /// @brief Retain the project services used to open, save and attach definitions.
    view_model_panel(asset_repository& repository, jobs::job_system& jobs,
                     diagnostics::services sinks,
                     std::function<std::shared_ptr<streaming::catalog_streamer>()> mount);
    /// @brief Compose the source list, table and selection Inspector.
    void append(panel_plan& plan, ui::layout_rect area, document_session& widget,
                bool compact = false);
    /// @brief Compose behavior settings independently of the element selection.
    void append_widget_settings(panel_plan& plan, ui::layout_rect area, document_session& widget);
    /// @brief Keep widget wiring visible alongside the ViewModels design preview.
    void append_reference_summary(panel_plan& plan, ui::layout_rect area,
                                  const document_session& widget) const;
    void begin_panel_frame(); ///< Clear actions from the previous workspace composition.
    /// @brief Run a command from the current panel composition.
    void execute(std::string_view command, std::uint64_t document_owner);
    /// @brief Route committed text and draft editing keys.
    bool input(std::span<const input::event> events);
    /// @brief Focus the draft for a persisted definition.
    void open(assets::asset_ref reference);
    bool docked = false;   ///< Reuse the same draft when editing beside a widget.
    bool settings = false; ///< Inspect the widget document independently of the selected element.

  private:
    /// @brief Show script asset and model-context choices for the widget.
    void append_widget_script(panel_plan& plan, ui::layout_rect area, document_session& widget,
                              const ui_content::model_context& context,
                              std::span<const asset_row> scripts);
    /// @brief Edit a pending Event route on the widget owner.
    void append_widget_route_draft(panel_plan& plan, ui::layout_rect area, document_session& widget,
                                   const ui_content::model_context& context);
    /// @brief Display the selected authored route with separate context, Event and handler rows.
    void append_widget_routes(panel_plan& plan, ui::layout_rect area, document_session& widget,
                              std::span<const asset_row> scripts);
    /// @brief Explain why a saved Lua source cannot supply a draft handler.
    std::string widget_handler_error(assets::asset_ref script, std::string_view handler) const;

    /// @brief One independent source document and its persisted identity.
    struct draft
    {
        /// @brief Validated schema and undo history.
        view_model_document document;
        /// @brief Project-relative source destination.
        std::string destination;
        /// @brief Catalog identity assigned on the first save.
        std::optional<assets::asset_ref> reference;
        /// @brief Expected saved catalog revision.
        std::uint64_t saved_revision = 0;
    };

    /// @brief Available views in the declaration table.
    enum class tab : std::uint8_t
    {
        /// @brief Scalar Fields and defaults.
        fields,
        /// @brief Ordered input protocols.
        actions,
        /// @brief Ordered notification protocols.
        events,
        /// @brief Keyed collection definitions.
        collections,
        /// @brief Affected widget and asset references.
        references
    };

    /// @brief Owner command produced by a rendered row.
    using operation = std::function<void()>;
    /// @brief Validated commit for one text draft.
    using edit = std::function<void(std::string_view)>;
    /// @brief Register a command with its visible row.
    void command(panel_plan& plan, ui::layout_rect row, std::string label, std::string id,
                 operation activate, bool enabled = true);
    /// @brief Compose one field with a bounded text edit.
    void field(panel_plan& plan, ui::layout_rect row, std::string label, std::string value,
               const std::string& id, edit apply);
    /// @brief Render declarations or references for the active schema.
    void declarations(panel_plan& plan, ui::layout_rect table, const document_session& widget,
                      ui::layout_rect inspector);
    /// @brief Show references to the active definition in the current widget and catalog.
    void append_model_references(panel_plan& plan, ui::layout_rect table,
                                 const document_session& widget, std::size_t available);
    /// @brief Show select, add, remove and pagination controls for one declaration type.
    template <class Entry>
    void append_declaration_rows(panel_plan& plan, ui::layout_rect table, std::size_t available,
                                 const std::vector<Entry>& entries);
    /// @brief Edit initial records and their typed item definitions.
    void collection_fields(panel_plan& plan, ui::layout_rect inspector);
    /// @brief Author initial keyed records in the active collection.
    void collection_records(panel_plan& plan, ui::layout_rect bounds);
    /// @brief Edit the selected Action or Event signature.
    void signal_fields(panel_plan& plan, ui::layout_rect inspector);
    /// @brief Edit a model or collection scalar Field.
    void scalar_fields(panel_plan& plan, ui::layout_rect inspector, bool collection = false);
    /// @brief List catalog sources and active drafts in the outline.
    void append_sources(panel_plan& plan, ui::layout_rect area);
    /// @brief Compose the history actions for the active source.
    void append_document_commands(panel_plan& plan, ui::layout_rect area, document_session& widget);
    /// @brief Add explicit checkpoint and recovery commands.
    void append_recovery_commands(panel_plan& plan, ui::layout_rect area);
    /// @brief Compose source settings and return the space left for declaration fields.
    ui::layout_rect append_source_properties(panel_plan& plan, ui::layout_rect area,
                                             document_session& widget, bool compact);
    /// @brief Persist the current draft through the native asset boundary.
    void save(document_session& widget);
    /// @brief Resolve the checkpoint for this source revision.
    [[nodiscard]] std::filesystem::path recovery_path() const;
    /// @brief Retire transient field selection and text edits.
    void reset_selection();
    /// @brief Apply a schema transaction.
    void change(const std::function<void(mvvm::definition&)>& update);
    /// @brief Append a declaration of the active type.
    void add_declaration();
    /// @brief Remove the selected declaration.
    void remove_declaration();
    /// @brief Borrow the current document's schema.
    const mvvm::definition& definition() const;

    /// @brief Project catalog and source authority.
    asset_repository& repository_;
    /// @brief Worker pool used for source acquisition.
    jobs::job_system& jobs_;
    /// @brief Optional logging and profiling endpoints.
    diagnostics::services sinks_;
    /// @brief Acquire a fresh catalog snapshot for the widget.
    std::function<std::shared_ptr<streaming::catalog_streamer>()> mount_;
    /// @brief Bounded independent schema drafts.
    std::vector<draft> drafts_;
    /// @brief Index of the active schema document.
    std::size_t active_ = 0;
    /// @brief Selected declaration row.
    std::size_t row_ = 0;
    /// @brief Selected signal parameter or collection Field.
    std::size_t member_ = 0;
    /// @brief Selected initial collection record.
    std::size_t record_ = 0;
    /// @brief Page of catalog sources and open drafts.
    std::size_t source_page_ = 0;
    /// @brief Active declaration namespace.
    tab tab_ = tab::fields;
    /// @brief Whether the current widget can restore a schema reference.
    bool widget_references_ = false;
    /// @brief Pending local context name for attachment.
    std::string context_;
    /// @brief Widget owner of the route picker.
    std::uint64_t widget_owner_ = 0;
    std::uint64_t command_owner_ = 0; ///< Active widget at the time the chrome was composed.
    /// @brief Index of the candidate script.
    std::size_t script_choice_ = 0;
    /// @brief Selected Event source context.
    std::size_t route_context_ = 0;
    /// @brief Selected Event in that context.
    std::size_t route_event_ = 0;
    /// @brief Currently displayed authored route.
    std::size_t route_page_ = 0;
    /// @brief Separate script choices and route drafting from the authored routes list.
    enum class widget_page : std::uint8_t
    {
        routes, ///< Inspect current subscriptions.
        script, ///< Choose the catalog Lua source and its context.
        add     ///< Draft one Event route.
    };

    widget_page widget_page_ = widget_page::routes; ///< Active Widget settings view.
    /// @brief Pending Lua function name.
    std::string route_handler_;
    /// @brief Committed Unicode field input.
    input::text_entry text_ = input::text_entry::bounded<65536>();
    /// @brief Identity of the current text field.
    std::string editing_;
    /// @brief Latest save, validation or recovery result.
    std::string status_;
    /// @brief Apply a submitted value to its selected owner.
    edit apply_;
    /// @brief Actions valid for the current chrome composition.
    std::map<std::string, operation, std::less<>> commands_;
};
} // namespace atlas::editor
