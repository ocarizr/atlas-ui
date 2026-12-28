/** @file @brief Type-oriented Atlas controls for one writable asset origin. */
#pragma once
#include "asset_files.hpp"
#include "content_query.hpp"
#include "document_workspace.hpp"
#include "material_inspector.hpp"
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>
#include <chrono>
#include <cstdint>

namespace atlas::editor
{
/// @brief Resolve a logical source key to the type used by the browser filters.
[[nodiscard]] std::optional<assets::asset_type> content_root_type(std::string_view key);
/// @brief Identify loose sources recognized by the selected type.
[[nodiscard]] bool supports_content_source(assets::asset_type type,
                                           const std::filesystem::path& path);
/// @brief Validate a destination before starting acquisition.
[[nodiscard]] std::optional<asset_transfer>
plan_content_import(const asset_repository& repository, std::string_view folder,
                    const std::filesystem::path& source);

/// @brief Asset authoring remains separate from document and tool contribution state.
class asset_panel
{
  public:
    /// @brief Testable native editor launch, receiving the workspace and optional source paths.
    using code_launcher = std::function<bool(std::span<const std::filesystem::path>)>;
    /// @brief Borrow a repository that outlives the panel.
    asset_panel(asset_repository& repository, std::filesystem::path root,
                code_launcher launch_code = launch_project_code);
    /// @brief Resolve a shader or widget Lua source from the current project catalog.
    bool open_code(std::optional<assets::asset_ref> source = {}) const;
    /// @brief Allocate a readable collision-free filename for a proposed widget script.
    [[nodiscard]] std::string widget_script_destination(std::string_view stem) const;
    /// @brief Create and attach a script to the current document, independent of its selection.
    bool create_widget_script(document_session& widget, std::string destination,
                              std::string context, jobs::job_system& jobs,
                              const diagnostics::services& sinks);

    /// @brief Code commands require the context of an external project.
    bool has_code_project() const noexcept
    {
        return repository_.project_layout() != nullptr;
    }

    void append(panel_plan& plan); ///< Materialize bounded rows, actions and reference details.
    void append_dock(panel_plan& plan, ui::layout_rect bounds); ///< Compact content browser.
    std::span<const assets::asset_record>
    catalog_records() const; ///< Borrow current project library metadata.
    bool keyboard(std::span<const input::event> events); ///< ASCII search while active.
    /// @brief Deliver committed text to the focused browser or material field.
    bool search_input(std::span<const input::event> events, std::string_view field = {});
    ///< Committed text in the focused search or material field.
    /// @brief Return whether a shared material occupies the contextual Inspector.
    bool append_material_inspector(panel_plan& plan, ui::layout_rect bounds) const;
    ///< Return whether a shared material occupies the contextual Inspector.
    void close_material_inspector(); ///< Restore the UI element Inspector.

    bool material_inspector_visible() const noexcept
    {
        return materials_.visible() || materials_.creating();
    } ///< Contextual asset Inspector visibility.

    /// @brief Submit or poll sampled element previews in the active Designer document.
    bool poll_document_images(const document_session& document, jobs::job_system& jobs,
                              const diagnostics::services& sinks);
    ///< Submit or poll sampled element previews in the active Designer document.
    /// @brief Associate decoded textures with paint geometry without editing the document.
    void append_document_images(panel_plan& plan, const document_session& document) const;
    ///< Associate decoded textures with paint geometry without editing the document.
    /// @brief Handle an owner command after routing returns.
    bool execute(const control_action& action, document_workspace* documents,
                 jobs::job_system& jobs, const diagnostics::services& sinks);
    bool poll(document_workspace* documents, jobs::job_system& jobs,
              const diagnostics::services&
                  sinks); ///< Complete ready inspection and update visible status.
    bool
    drop(assets::asset_id identity, std::string_view target, document_session& document,
         jobs::job_system& jobs,
         const diagnostics::services& sinks); ///< Copy a reference in one document transaction.
    bool visible = false;                     ///< Toggle browser against the document preview.
  private:
    std::optional<assets::asset_ref> selected() const; ///< Reject stale or absent selection.
    /// @brief Resolve the selected asset by its stable ID.
    bool select_asset(std::string_view identity);
    bool
    select_shader(std::string_view identity); ///< Resolve repeated clicks before opening a source.
    /// @brief Apply catalog history and deletion with document reference protection.
    bool mutate(control_kind kind, document_workspace* documents);
    bool transfer(control_kind kind); ///< Resolve file selection and begin preparation.
    /// @brief Render one result with its optional drag offer.
    void append_asset_row(panel_plan& plan, ui::layout_rect bounds,
                          const assets::asset_record& record, bool missing,
                          const std::string& label);
    /// @brief List folders and filtered sources in the dock.
    void append_content_results(panel_plan& plan, ui::layout_rect bounds);
    /// @brief Verify that the requested content folder is reachable from the current selection.
    void open_folder(std::string_view destination);
    /// @brief Dispatch a routed browser action.
    void content_command(std::string_view command);
    /// @brief Route Content Browser forms and prepare dependent document publication.
    void execute_content(std::string_view target, document_workspace* documents,
                         jobs::job_system& jobs, const diagnostics::services& sinks);
    /// @brief Resolve the current stable selection and route either source or document opening.
    bool open_selected(std::string_view target, document_workspace* documents,
                       jobs::job_system& jobs, const diagnostics::services& sinks);
    /// @brief Choose a source and stage the import destination.
    void prepare_content_import();
    /// @brief Commit a named shader source from the creation form.
    void confirm_shader_creation(std::string_view draft_name);
    /// @brief Route the shader creation form independently of browser navigation.
    bool shader_creation_command(std::string_view command);
    /// @brief Reparse the query and rewind the results page.
    void change_content_query();
    void
    replace_content_query(std::string_view value); ///< Admit a generated filter before applying it.
    void prepare_document_images(
        std::vector<std::pair<assets::asset_ref, std::uint64_t>> revisions, jobs::job_system& jobs,
        const diagnostics::services& sinks); ///< Replace the active document's image requests.
    /// @brief Materialize filtered rows and stable drag offers.
    void append_rows(panel_plan& plan, ui::layout_rect bounds, std::size_t per_page,
                     std::string_view query);
    asset_repository& repository_; ///< Durable metadata authority.
    std::filesystem::path root_;   ///< Authorized typed content origin.
    code_launcher launch_code_;    ///< Native workspace and source launch.
    material_inspector materials_; ///< Shared asset authoring state.
    std::unique_ptr<streaming::asset_streamer> document_image_source_; ///< Outlives its cache.
    std::unique_ptr<ui_images::image_cache> document_image_cache_;     ///< Ready decode owner.
    /// @brief Requested revisions from the active document, independent of UI selection.
    std::vector<std::pair<assets::asset_ref, std::uint64_t>> document_image_revisions_;
    ///< Requested revisions from the active document, independent of UI selection.
    std::map<assets::asset_ref, std::uint64_t> document_image_keys_; ///< Per-asset decode request.
    ui_images::image_frame document_images_;               ///< Retained CPU decode snapshot.
    assets::asset_type type_ = assets::asset_type::ui;     ///< Active category.
    std::optional<assets::asset_ref> selected_{};          ///< Stable selection.
    std::chrono::steady_clock::time_point shader_click_{}; ///< Prior shader row release.
    std::size_t page_ = 0;                                 ///< Bounded list page.
    std::string query_;                                    ///< ASCII path search.
    input::text_entry dock_query_ =
        input::text_entry::bounded<512>(); ///< Focused committed-Unicode search.
    content_query content_query_;          ///< Parsed predicates and type selection.
    std::string folder_;                   ///< Relative to the writable workspace.
    std::optional<content_listing> files_; ///< Bounded scan for the displayed folder.

    /// @brief Hold the transfer and its physical destination until confirmation.
    struct staged_import
    {
        asset_transfer request;            ///< Transfer checked again when admitted.
        std::filesystem::path destination; ///< Authorized path displayed in the dock.
    };

    std::optional<staged_import> import_;          ///< Validated file awaiting confirmation.
    std::optional<input::text_entry> shader_name_; ///< Shader creation form and local name draft.
    /// @brief Identify the menu occupying the dock.
    enum class content_menu : std::uint8_t
    {
        closed,  ///< Show the browser results.
        filters, ///< Show the type checkboxes.
        add      ///< Show the import and creation choices.
    };
    content_menu menu_ = content_menu::closed;           ///< Open dock menu.
    std::size_t content_page_ = 0;                       ///< Current results page.
    std::size_t filter_page_ = 0;                        ///< Current type checkbox page.
    std::uint64_t displayed_bytes_{};                    ///< Last progress value sent to the view.
    std::string active_import_;                          ///< Destination of the accepted import.
    std::optional<assets::asset_ref> refreshing_shader_; ///< Pending shader revision.
    std::string status_;                                 ///< Preparation status and failures.
};
} // namespace atlas::editor
