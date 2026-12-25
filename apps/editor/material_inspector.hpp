/** @file @brief Asset-owned material editing and preview state. */
#pragma once
#include "asset_files.hpp"
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>
#include <atlas/ui_images/image_cache.hpp>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <map>

namespace atlas::editor
{
/// @brief Share stable renderer slots between the Inspector and element animation channels.
class material_inspector
{
  public:
    explicit material_inspector(asset_repository& repository); ///< One writable asset owner.
    void begin(std::string destination); ///< Start with no selected shader or assignments.
    void select(assets::asset_ref asset, jobs::job_system& jobs,
                const diagnostics::services& sinks); ///< Reopen or resume the shared draft.
    void close(); ///< Return to the selected UI element while retaining staged edits.
    [[nodiscard]] bool creating() const noexcept; ///< Creation uses the Content Browser dock.
    [[nodiscard]] bool visible() const noexcept;  ///< Asset Inspector owns the Inspector dock.
    /// @brief Return the shader of the selected template or resolved override.
    [[nodiscard]] std::optional<assets::asset_ref> active_shader() const;
    /// @brief Route a material command and return a newly committed asset when available.
    [[nodiscard]] std::optional<assets::asset_ref>
    execute(std::string_view command, jobs::job_system& jobs, const diagnostics::services& sinks,
            const asset_repository::authored_publication& publish = {});
    bool input(std::span<const input::event> events, std::string_view field); ///< Focused text.
    void append_creation(panel_plan& plan, ui::layout_rect bounds) const;     ///< Shader picker.
    void append(panel_plan& plan, ui::layout_rect bounds) const; ///< Shared asset and preview.
    /// @brief Revalidate the current shader after accepting new source bytes.
    void catalog_changed(assets::asset_ref shader, jobs::job_system& jobs,
                         const diagnostics::services& sinks);
    ///< Revalidate the selected shader after an accepted source change.
    /// @brief Keep a successful preview after a rejected refresh.
    void stale(assets::asset_ref shader, std::string diagnostic);
    /// @brief Admit or collect the sampled preview's buffer-only image decode.
    bool poll_preview(jobs::job_system& jobs, const diagnostics::services& sinks);
    ///< Admit or collect the sampled preview's buffer-only image decode.

  private:
    /// @brief A compiled source and its stable Inspector field names.
    struct shader_state
    {
        ui::material_kind kind = ui::material_kind::shape;   ///< Validated pixel ABI.
        std::vector<ui_renderer::material_parameter> fields; ///< Reflected slots and aliases.
        std::shared_ptr<const std::string> source;           ///< Null selects the built-in program.
        std::uint64_t key = 0; ///< Distinct from all accepted preview generations.
    };

    /// @brief A history entry owns the description and exact shader compiled for it.
    struct edit_state
    {
        ui_content::material_edit value;           ///< Sparse asset-owned assignments.
        shader_state shader;                       ///< Last compiled shader for this revision.
        std::optional<assets::asset_ref> parent{}; ///< Template identity for a sparse override.
        ui::material_style inherited{};            ///< Template defaults without local assignments.
        std::optional<assets::asset_ref> inherited_texture{}; ///< Template sample, if any.
        [[nodiscard]] std::string xml() const; ///< Serialize only the owning asset's values.
        /// @brief Resolve the effective sample without creating an assignment.
        [[nodiscard]] std::optional<assets::asset_ref> texture() const;
        ///< Resolve the effective sample without creating an assignment.
        [[nodiscard]] std::optional<ui::material_style>
        resolved() const; ///< Resolve inherited scalar defaults.
    };

    /// @brief Keep local edits scoped to one persistent catalog identity.
    struct asset_state
    {
        assets::source_locator locator; ///< Last saved source.
        std::uint64_t revision = 0;     ///< Optimistic check against external changes.
        edit_state current;             ///< Editable values for the shared asset.
        std::string saved;              ///< Canonical baseline for dirty detection.
        std::vector<edit_state> undo;   ///< Bounded asset-local edits.
    };

    /// @brief Hold a material name and shader before publishing the source.
    struct creation_state
    {
        std::string folder; ///< Authorized relative destination.
        input::text_entry name = input::text_entry::bounded<240>(); ///< New asset name.
        std::optional<assets::asset_ref> shader{};                  ///< Explicitly chosen shader.
    };
    enum class picker : std::uint8_t
    {
        none,     ///< Display typed material fields.
        shader,   ///< Search registered HLSL sources.
        texture,  ///< Search registered textures.
        migration ///< Compare assignments before changing the shader.
    }; ///< Inspector picker or staged replacement review.

    /// @brief Resolve a typed asset to its current source locator.
    [[nodiscard]] const assets::asset_record* record(assets::asset_ref asset) const;
    /// @brief Reflect a shader against the accepted material ABI.
    [[nodiscard]] std::optional<shader_state> compile(assets::asset_ref shader,
                                                      jobs::job_system& jobs,
                                                      const diagnostics::services& sinks) const;
    /// @brief Load the saved values and validated shader for one asset.
    [[nodiscard]] std::optional<edit_state> read(const assets::asset_record& source,
                                                 jobs::job_system& jobs,
                                                 const diagnostics::services& sinks) const;
    /// @brief Filter registered shader or texture assets by name.
    [[nodiscard]] std::vector<asset_row> choices(assets::asset_type type) const;
    /// @brief Look up the selected editable asset.
    [[nodiscard]] const asset_state* current() const noexcept;
    /// @brief Require a selected template or override.
    [[nodiscard]] asset_state* writable();
    void apply(edit_state next); ///< Stage one undoable change.
    /// @brief Resolve a material input and verify its current scalar before editing.
    void open_scalar(std::string_view command, const asset_state& state);
    /// @brief Stage one Inspector command.
    void edit(std::string_view command, jobs::job_system& jobs, const diagnostics::services& sinks);
    /// @brief Prepare replacement and migration before confirmation.
    void stage_shader(assets::asset_ref shader, jobs::job_system& jobs,
                      const diagnostics::services& sinks);
    /// @brief Persist the active asset and its dependent document updates.
    [[nodiscard]] std::optional<assets::asset_ref>
    save(const asset_repository::authored_publication& publish);
    /// @brief Persist a newly named shared material.
    [[nodiscard]] std::optional<assets::asset_ref> create(jobs::job_system& jobs,
                                                          const diagnostics::services& sinks);
    /// @brief Compose a filtered material input asset picker.
    void append_picker(panel_plan& plan, ui::layout_rect bounds, float top,
                       assets::asset_type type) const;
    /// @brief Show only compatible scalar and color slots.
    void append_parameters(panel_plan& plan, ui::layout_rect bounds,
                           const asset_state& state) const;
    /// @brief Produce an independent UI quad for the staged material.
    void append_preview(panel_plan& plan, ui::layout_rect bounds, const edit_state& state) const;

    asset_repository& repository_; ///< Durable metadata and authorized source paths.
    std::map<assets::asset_ref, asset_state>
        edits_; ///< Drafts survive switching Inspector selection.
    std::map<assets::asset_ref, std::string> stale_shaders_; ///< Rejected source diagnostics.
    std::optional<assets::asset_ref> selected_;              ///< Owns one visible Inspector.
    std::optional<creation_state> creation_;                 ///< Explicit create dialog.
    std::optional<edit_state> replacement_; ///< Shader replacement pending confirmation.
    input::text_entry query_ =
        input::text_entry::bounded<128>(); ///< Bounded shader or texture name filter.
    input::text_entry scalar_ = input::text_entry::bounded<64>(); ///< Staged scalar field text.
    std::optional<ui::property> field_; ///< Active scalar or color component.
    picker picker_ = picker::none;      ///< Shared modal area.
    std::size_t page_ = 0;              ///< Picker or field page.
    std::string title_;                 ///< Current shared asset's caption.
    std::string status_;                ///< Validation, stale preview and persistence diagnostics.
    std::unique_ptr<streaming::asset_streamer> image_source_; ///< Outlives the cache acquisition.
    std::unique_ptr<ui_images::image_cache> image_cache_;     ///< One ready-job image preview.
    std::optional<std::pair<assets::asset_ref, std::uint64_t>>
        image_revision_;                                         ///< Decode identity.
    std::uint64_t image_request_ = 0;                            ///< Cache request key.
    std::shared_ptr<const renderer_content::image_data> pixels_; ///< Immutable decoded texture.
    bool image_failed_ = false; ///< Keep a failed request from repeating every frame.
};
} // namespace atlas::editor
