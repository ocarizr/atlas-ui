/** @file @brief Type-oriented Atlas controls for one writable asset origin. */
#pragma once
#include "asset_files.hpp"
#include "content_query.hpp"
#include "document_workspace.hpp"
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>
#include <cstdint>

namespace atlas::editor
{
/// @brief Resolve a logical source key to the type used by the browser filters.
[[nodiscard]] assets::asset_type content_root_type(std::string_view key);
/// @brief Identify loose sources recognized by the selected type.
[[nodiscard]] bool supports_content_source(assets::asset_type type,
                                           const std::filesystem::path& path);
/// @brief Validate a destination before starting acquisition.
[[nodiscard]] asset_transfer plan_content_import(const asset_repository& repository,
                                                 std::string_view folder,
                                                 const std::filesystem::path& source);

/// @brief Asset authoring remains separate from document and tool contribution state.
class asset_panel
{
  public:
    /// @brief Testable native editor launch, receiving the workspace and optional source paths.
    using code_launcher = std::function<void(std::span<const std::filesystem::path>)>;
    /// @brief Borrow a repository that outlives the panel.
    asset_panel(asset_repository& repository, std::filesystem::path root,
                code_launcher launch_code = launch_project_code);
    /// @brief Resolve a shader or widget Lua source from the current project catalog.
    void open_code(std::optional<assets::asset_ref> source = {}) const;

    /// @brief Code commands require the context of an external project.
    bool has_code_project() const noexcept
    {
        return repository_.project_layout() != nullptr;
    }

    void append(panel_plan& plan); ///< Materialize bounded rows, actions and reference details.
    void append_dock(panel_plan& plan, ui::layout_rect bounds); ///< Compact content browser.
    std::span<const assets::asset_record>
    catalog_records() const; ///< Borrow current project library metadata.
    bool keyboard(std::span<const input::event> events);     ///< ASCII search while active.
    bool search_input(std::span<const input::event> events); ///< Committed text in focused search.
    /// @brief Handle an owner command after routing returns.
    bool execute(const control_action& action, document_workspace* documents,
                 jobs::job_system& jobs, const diagnostics::services& sinks);
    bool poll(document_workspace* documents, jobs::job_system& jobs,
              const diagnostics::services&
                  sinks); ///< Complete ready inspection and update visible status.
    void
    drop(assets::asset_id identity, std::string_view target, document_session& document,
         jobs::job_system& jobs,
         const diagnostics::services& sinks); ///< Copy a reference in one document transaction.
    bool visible = false;                     ///< Toggle browser against the document preview.
  private:
    assets::asset_ref selected() const; ///< Reject stale or absent selection.
    /// @brief Resolve the selected asset by its stable ID.
    void select_asset(std::string_view identity);
    /// @brief Apply catalog history and deletion with document reference protection.
    bool mutate(control_kind kind, document_workspace* documents);
    void transfer(control_kind kind); ///< Resolve file selection and begin preparation.
    /// @brief Render one result with its optional drag offer.
    void append_asset_row(panel_plan& plan, ui::layout_rect bounds,
                          const assets::asset_record& record, bool missing,
                          const std::string& label);
    /// @brief List folders and filtered sources in the dock.
    void append_content_results(panel_plan& plan, ui::layout_rect bounds);
    /// @brief Dispatch a routed browser action.
    void content_command(std::string_view command);
    /// @brief Choose a source and stage the import destination.
    void prepare_content_import();
    /// @brief Commit a named shader source from the creation form.
    void confirm_shader_creation(std::string_view draft_name);
    /// @brief Route the shader creation form independently of browser navigation.
    bool shader_creation_command(std::string_view command);
    /// @brief Reparse the query and rewind the results page.
    void change_content_query();
    /// @brief Materialize filtered rows and stable drag offers.
    void append_rows(panel_plan& plan, ui::layout_rect bounds, std::size_t per_page,
                     std::string_view query);
    asset_repository& repository_;                     ///< Durable metadata authority.
    std::filesystem::path root_;                       ///< Authorized typed content origin.
    code_launcher launch_code_;                        ///< Native workspace and source launch.
    assets::asset_type type_ = assets::asset_type::ui; ///< Active category.
    std::optional<assets::asset_ref> selected_{};      ///< Stable selection.
    std::size_t page_ = 0;                             ///< Bounded list page.
    std::string query_;                                ///< ASCII path search.
    input::text_entry dock_query_{512};                ///< Focused committed-Unicode search.
    content_query content_query_;                      ///< Parsed predicates and type selection.
    std::string folder_;                               ///< Relative to the writable workspace.
    std::optional<content_listing> files_;             ///< Bounded scan for the displayed folder.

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
    content_menu menu_ = content_menu::closed; ///< Open dock menu.
    std::size_t content_page_ = 0;             ///< Current results page.
    std::size_t filter_page_ = 0;              ///< Current type checkbox page.
    std::string active_import_;                ///< Destination of the accepted import.
    bool refreshing_shader_ = false;           ///< Explicit refresh awaiting catalog collection.
    std::string status_;                       ///< Preparation status and failures.
};
} // namespace atlas::editor
