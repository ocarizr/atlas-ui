/** @file @brief Editor-owned commands, stable selection and isolated preview publication. */
#pragma once
#include <atlas/ui_content/instance.hpp>

namespace atlas::editor
{
/// @brief Supported built-in presets in authored panel variant order.
enum class element_type : std::uint8_t
{
    /// @brief Shared overlay container.
    overlay,
    /// @brief Painted leaf preset.
    visual,
    /// @brief Single-content sizing container.
    size_box,
    /// @brief Horizontal stack container.
    horizontal,
    /// @brief Vertical stack container.
    vertical,
    /// @brief Anchor-positioned container.
    canvas,
    /// @brief Single-content viewport container.
    scroll,
    /// @brief Track-based grid container.
    grid
};

/// @brief Placement relative to a hierarchy target.
enum class hierarchy_position : std::uint8_t
{
    /// @brief Insert into the destination container.
    inside,
    /// @brief Insert before the destination sibling.
    before,
    /// @brief Insert after the destination sibling.
    after
};

/// @brief User-facing labels for the supported presets.
inline constexpr std::array element_type_names{"Overlay",  "Visual", "Size box", "Horizontal",
                                               "Vertical", "Canvas", "Scroll",   "Grid"};

/// @brief Bounded operations available to the inspector and hierarchy.
enum class edit_kind : std::uint8_t
{
    add_child,     ///< Append a generic painted leaf to the selected panel.
    remove,        ///< Remove the selected subtree, except the document root.
    narrower,      ///< Reduce the selected element's requested width.
    wider,         ///< Increase the selected element's requested width.
    toggle_visible ///< Change the selected element's authored visibility.
};

/// @brief Create the generic viewport document used for a new editor session.
[[nodiscard]] ui_content::document new_document();

/// @brief One editor owner retains authored values and builds a separate preview candidate.
class document_session
{
  public:
    /// @brief Build the initial preview from an authored document.
    document_session(ui_content::document source, const ui_content::construction& options,
                     std::shared_ptr<streaming::catalog_streamer> assets = {});
    [[nodiscard]] const ui_content::document&
    document() const noexcept;                                ///< Current authoring values.
    [[nodiscard]] std::string_view selected() const noexcept; ///< Stable selected element ID.
    [[nodiscard]] ui::element_tree& preview(); ///< The isolated runtime tree used for presentation.
    [[nodiscard]] bool dirty() const noexcept; ///< Current revision differs from the last save.
    [[nodiscard]] std::uint64_t identity() const noexcept;    ///< Nonreused owner across documents.
    [[nodiscard]] std::uint64_t revision_id() const noexcept; ///< Current immutable revision ID.
    [[nodiscard]] bool can_undo() const noexcept; ///< Whether an earlier edit remains retained.
    [[nodiscard]] bool can_redo() const noexcept; ///< Whether an undone edit remains retained.
    bool select(std::string_view id); ///< Preserve selection when the requested element is absent.

    [[nodiscard]] bool valid() const noexcept
    {
        return identity_ && preview_ && current_.id;
    } ///< Selection alone creates no history entry.

    bool apply(edit_kind command); ///< Validate and atomically publish a single authored edit.
    bool can_reparent(std::string_view source,
                      std::string_view destination) const; ///< Pure structural preflight.
    bool reparent(std::string_view source,
                  std::string_view destination); ///< Atomic move with one undo.
    /// @brief Return an insertion diagnostic or an empty string.
    std::string insertion_rejection(std::string_view parent) const;
    /// @brief Evaluate a move before committing a change.
    std::string move_rejection(std::string_view source, std::string_view destination,
                               hierarchy_position position) const;
    /// @brief Append a typed child using the parent’s rules.
    bool insert_element(element_type type, std::string_view parent);
    /// @brief Insert an independent catalog-backed widget placement.
    bool insert_widget(std::string_view parent, assets::asset_ref reference,
                       std::string_view name = {});
    /// @brief Check structural and catalog placement rules without opening the source.
    std::string widget_rejection(assets::asset_ref reference, std::string_view parent) const;
    /// @brief Move a subtree according to the requested placement.
    bool move_element(std::string_view source, std::string_view destination,
                      hierarchy_position position);
    /// @brief Copy a subtree with new IDs and stable internal relationships.
    bool duplicate_element(std::string_view source);
    /// @brief Add a container around an authored subtree in one revision.
    bool wrap_element(std::string_view source, element_type type);
    /// @brief Explicitly normalize a parent’s Overlay paint order.
    bool normalize_overlay_layers(std::string_view parent);
    /// @brief Validate and apply an edit to an authored element.
    bool edit_element(std::string_view id, const std::function<void(ui_content::element&)>& edit);
    /// @brief Apply the same field edit to several elements in one revision.
    bool edit_elements(std::span<const std::string> ids,
                       const std::function<void(ui_content::element&)>& edit);
    /// @brief Attach a catalog definition to a named document-local context in one edit.
    bool attach_model(ui_content::model_context context,
                      std::shared_ptr<streaming::catalog_streamer> mount = {});
    /// @brief List fields whose defaults fit the runtime property's type and range.
    [[nodiscard]] std::vector<std::string> compatible_fields(std::string_view context,
                                                             ui::property property) const;
    /// @brief Replace a selected element's one-way route while keeping the authored literal.
    bool set_property_binding(ui::property property, std::string_view context,
                              std::string_view field);
    /// @brief Retire the selected element's route and restore its authored literal.
    bool remove_property_binding(ui::property property);
    /// @brief Format the selected route's typed preview value or its precise resolution error.
    [[nodiscard]] std::string
    property_binding_value(const ui_content::property_binding& route) const;
    /// @brief Return the local context's declared Events and ordered parameter types.
    [[nodiscard]] std::vector<mvvm::signal_definition> model_events(std::string_view context) const;
    /// @brief Read the active design-preview value without editing the schema or widget.
    [[nodiscard]] std::optional<mvvm::value>
    preview_value(const ui_content::property_binding& route) const;
    /// @brief Validate and replace a value in the private preview only.
    bool set_preview_value(std::string_view context, std::string_view field,
                           const mvvm::value& value);
    /// @brief Return a preview Field to its saved schema default.
    bool reset_preview_value(std::string_view context, std::string_view field);
    /// @brief Save a widget-owned behavior draft without executing its Lua source.
    bool set_widget_behavior(std::optional<ui_content::widget_behavior> behavior,
                             std::shared_ptr<streaming::catalog_streamer> mount = {},
                             const std::function<bool()>& persist = {});
    /// @brief Resolve the current element's sampled source after material inheritance.
    [[nodiscard]] std::optional<assets::asset_ref> preview_texture(std::string_view element) const;
    /// @brief Resolve a stable ID in the current isolated preview.
    [[nodiscard]] ui::element_handle preview_element(std::string_view id) const;
    std::string
    preview_owner(ui::element_handle target) const; ///< Map a rendered child to its editable owner.
    bool undo(); ///< Restore a retained authored revision and rebuild preview.
    bool redo(); ///< Reapply a retained authored revision and rebuild preview.
    /// @brief Commit one complete widget-local timeline edit to document history.
    bool
    edit_animations(const std::function<void(std::vector<ui_content::authored_animation>&)>& edit);
    /// @brief Pose a clip in the isolated preview without firing its event keys.
    bool seek_animation_preview(std::string_view clip, ui_content::animation_time time);
    bool clear_animation_preview(); ///< Restore the pose captured before preview.
    /// @brief Advance the current preview player and return its ordered notifications.
    [[nodiscard]] std::optional<std::vector<ui_content::animation_event>>
    advance_animation_preview(ui_content::animation_time delta);
    bool reverse_animation_preview(); ///< Change current direction without moving the playhead.
    /// @brief List compatible scalar targets on the selected element.
    [[nodiscard]] std::vector<ui::property> animation_channels(std::string_view element) const;
    /// @brief Read the value that an explicit recording command will capture.
    [[nodiscard]] float animation_value(std::string_view element, ui::property field) const;
    /// @brief Validate selected semantics and commit one undoable source revision.
    bool set_accessibility(std::optional<ui::accessible_element> descriptor, bool decorative);
    /// @brief Commit one validated generator edit; realized entries never enter authored history.
    bool set_generation(std::optional<ui_content::generation_definition> definition);
    /// @brief Available typed model/collection routes in this preview.
    std::vector<std::pair<std::string, std::string>> generation_sources() const;
    /// @brief Read-only realization of the selected authored host.
    std::vector<ui_content::entry_ticket> generation_entries() const;
    ui_content::generation_statistics generation_statistics() const; ///< Selected host counters.
    void
    measure_preview(const ui::layout_snapshot& geometry); ///< Realize measured virtual entries.
    std::vector<std::string>
    generation_height_fields(const ui_content::generation_definition& source)
        const; ///< Numeric source fields offered by the inspector.
    bool set_color_key(std::string key,
                       bool material = false);   ///< One validated tint-reference edit.
    std::vector<std::string> color_keys() const; ///< Available keys in the preview's own context.
    [[nodiscard]] const std::shared_ptr<ui::palette_context>&
    palette_context() const noexcept; ///< Project context, never the editor chrome context.
    /// @brief Preflight a new contract before persistence; compatible colors retain the tree.
    bool select_palette(std::shared_ptr<const ui::palette> candidate,
                        const std::function<bool()>& persist = {});
    ///< Validate a selected element's semantics and commit one undoable source revision.
    bool replace(ui_content::document source, bool saved); ///< Publish valid replacement only.
    bool restore(ui_content::document source); ///< Restore recovery as an undoable dirty edit.
    void mark_saved() noexcept; ///< Record the current revision after persistence succeeds.
    /// @brief Assign an image or material through a retained immutable catalog mount.
    bool assign_asset(assets::asset_ref reference,
                      std::shared_ptr<streaming::catalog_streamer> mount,
                      std::string_view element = {});
    /// @brief Refresh only derived preview services, preserving authoring and dirty state.
    bool refresh_assets(std::shared_ptr<streaming::catalog_streamer> mount);
    bool
    references_asset(assets::asset_ref reference) const; ///< Include retained undo/redo states.

  private:
    friend class accessibility_workspace; ///< Build and inspect an isolated design instance.
    friend class document_workspace; ///< Workspace-wide palette changes preflight every document.

    /// @brief Scoped values carried from one isolated design preview to its replacement.
    struct preview_override
    {
        std::string_view context; ///< Borrowed widget context name.
        std::string_view field;   ///< Borrowed schema Field name.
        mvvm::value value;        ///< Owned test value.
    };

    /// @brief A history entry owns authored values independently from the runtime state.
    struct revision
    {
        ui_content::document source; ///< Editable values owned by one history entry.
        std::string selected;        ///< Selection to restore when this entry becomes active.
        std::uint64_t id = 0;        ///< Unique revision identity for persistence state.
    };

    /// @brief Validate a private candidate without changing active state.
    [[nodiscard]] std::unique_ptr<ui_content::instance>
    make_preview(const ui_content::document& source,
                 const std::shared_ptr<streaming::catalog_streamer>& mount = {},
                 std::shared_ptr<ui::palette_context> palette = {},
                 std::span<const preview_override> overrides = {}, bool inspection = false);
    [[nodiscard]] std::uint64_t allocate_revision(); ///< Allocate a fresh persistence identity.
    /// @brief Allocate a new element ID within the current session.
    std::string allocate_element_id(const ui_content::document& source);
    /// @brief Build the preview before replacing the current revision.
    bool publish_edit(ui_content::document source, std::string selected,
                      std::shared_ptr<streaming::catalog_streamer> mount = {},
                      const std::function<bool()>& persist = {});
    /// @brief Publish a validated authored candidate and report rejected values.
    bool publish_hierarchy(ui_content::document source, std::string selected);
    const std::uint64_t identity_;     ///< Stable owner identity independent of local revisions.
    ui_content::construction options_; ///< Stable streamer reference and retained services.
    revision current_;                 ///< Current authoring and selection.
    std::shared_ptr<streaming::catalog_streamer> asset_mount_; ///< Outlives the composed preview.
    std::unique_ptr<ui_content::instance> preview_;            ///< Independent live UI state.
    std::uint64_t saved_ = 0;         ///< Identity of the last successful save.
    std::uint64_t next_revision_ = 1; ///< Nonreused revision identity.
    std::vector<revision> undo_;      ///< Oldest to newest, with a bounded retention policy.
    std::vector<revision> redo_;      ///< Oldest to newest undo results.
    std::uint64_t next_id_ = 1;       ///< Monotonic generated suffix within this session.
    ui_content::animation_handle animation_preview_{}; ///< Handle scoped to the current tree.
    std::string animation_clip_;                       ///< Current clip identity for preview reuse.
    std::uint64_t animation_frame_ = 2;                ///< Follows initial preview construction.
    /// @brief Retain scoped preview services and isolate inspection from live commands.
    ui_content::construction preview_options(streaming::catalog_streamer& storage,
                                             std::shared_ptr<ui::palette_context> palette,
                                             bool inspection) const;
    bool publish_animation_preview(); ///< Apply the sampled runtime commands.
};
} // namespace atlas::editor
