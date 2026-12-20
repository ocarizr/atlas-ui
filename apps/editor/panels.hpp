/** @file @brief Value-only Atlas editor panel and control descriptions. */
#pragma once
#include "document_session.hpp"
#include <atlas/localization/context.hpp>
#include <atlas/ui/paint_engine.hpp>
#include <atlas/ui_images/image_cache.hpp>
#include <limits>

namespace atlas::renderer_content
{
struct image_data; ///< Immutable decoded pixels.
}

namespace atlas::editor
{
inline constexpr std::size_t hierarchy_page_size = 12; ///< Rows shown per hierarchy page.
/// @brief Reserve a paint key for the single sampled Inspector swatch.
inline constexpr auto material_preview_texture_key = std::numeric_limits<std::uint64_t>::max();
///< Editor-reserved preview texture key outside the glyph atlas range.
/// @brief Reserve the high key range for document image bindings.
inline constexpr std::uint64_t document_image_key_bit = std::uint64_t{1} << 63;
///< Editor-reserved range for decoded document image keys.

/// @brief Named routes produced by editor controls.
enum class control_kind : std::uint8_t
{
    none,                    ///< Passive decoration.
    select,                  ///< Select by authored identity.
    add_child,               ///< Append a generic leaf.
    remove,                  ///< Remove a subtree.
    narrower,                ///< Reduce requested width.
    wider,                   ///< Increase requested width.
    toggle_visible,          ///< Toggle authored visibility.
    undo,                    ///< Restore previous revision.
    redo,                    ///< Reapply a retained revision.
    new_document,            ///< Replace with the generic initial document.
    save,                    ///< Persist the active document.
    reopen,                  ///< Reload the selected file.
    previous,                ///< Browse the preceding hierarchy page.
    next,                    ///< Browse the next hierarchy page.
    cycle_tool,              ///< Cycle preview and registered tool contributions.
    cycle_document,          ///< Select the next independent session.
    document_tab,            ///< Activate a specific live document owner.
    workspace_shell,         ///< Switch workspace, ribbon group or dock arrangement.
    unavailable,             ///< Visible command awaiting its capability owner.
    close_document,          ///< Preserve active edits to recovery before closing.
    recover_document,        ///< Explicitly restore recovery without replacing the source file.
    assets_toggle,           ///< Toggle the typed asset panel.
    assets_type,             ///< Cycle the asset category.
    assets_search,           ///< Focus a dock-local text entry.
    assets_content,          ///< Navigate or apply a Content Browser command.
    assets_select,           ///< Select a stable asset ID.
    assets_shader_select,    ///< Select a shader row on pointer release.
    assets_import,           ///< Import or register a source.
    assets_move,             ///< Move a source preserving identity.
    assets_relink,           ///< Replace a missing source.
    assets_refresh,          ///< Detect changed bytes.
    assets_remove,           ///< Remove unreferenced registration.
    assets_undo,             ///< Undo an asset catalog edit.
    assets_redo,             ///< Redo an asset catalog edit.
    assets_cancel,           ///< Cancel source preparation.
    assets_open,             ///< Open an authored UI asset.
    assets_assign,           ///< Assign a typed element reference.
    assets_next,             ///< Cycle the next page.
    assets_settings,         ///< Advance importer settings.
    flow_toggle,             ///< Switch between the graph workspace and ordinary UI authoring.
    drop_asset,              ///< Assign a dragged stable asset reference.
    generation,              ///< Stage or apply homogeneous entry generation.
    accessibility,           ///< Stage or apply a dedicated accessibility inspector edit.
    accessibility_workspace, ///< Semantic inspection and independent focus replay.
    theme,                   ///< Edit chrome theme preferences independently from project UI.
    color_source,            ///< Select a literal or preview-contract semantic tint.
    project_palette,         ///< Author and explicitly select project palette assets.
    view_model,              ///< Independent ViewModel source and context authoring.
    localization,            ///< Draft translation commands with their own history.
    animation,               ///< Widget-local timeline, clip and keyframe authoring.
    designer,                ///< Authoring actions owned by the UI Designer.
    designer_drop,           ///< Typed hierarchy destination.
    flow                     ///< Typed graph/inspector command, applied after Atlas input dispatch.
};

/// @brief Owned command materialized from a control after pointer release.
struct control_action
{
    control_kind kind = control_kind::none; ///< Command vocabulary.
    std::string target;                     ///< Stable element ID for selection.
    float delta = 0;                        ///< Logical splitter movement on its axis.
    bool operator==(const control_action&) const = default; ///< Match logical focus identities.
};

/// @brief One chrome rectangle and optional shaped label.
struct control
{
    ui::layout_rect bounds;                               ///< Logical rectangle.
    std::array<float, 4> color;                           ///< Linear panel or control background.
    std::string label;                                    ///< User-facing caption.
    control_action action{};                              ///< Optional pointer action.
    std::optional<ui::drag_source_options> source{};      ///< Immutable drag offer.
    std::optional<ui::drop_target_options> destination{}; ///< Typed drop policy.
    std::function<bool(const ui::drag_event&)> accepts{}; ///< Pure dynamic target guard.
    std::string_view color_key{}; ///< Optional chrome swatch; empty uses control/surface role.
    std::string help{};           ///< Additional accessible command context.
    accessibility::role role = accessibility::role::button; ///< Interactive semantic role.
    bool enabled = true;                                    ///< Disabled commands admit no input.
    bool selected = false;                                  ///< Current tab or workspace.
    std::optional<bool> horizontal_splitter{}; ///< Horizontal or vertical pointer movement.
    std::string_view icon{};                   ///< Optional visible glyph beside the command label.
    bool wrap = false; ///< Wrap multiline prompt paths and validation feedback within their bounds.
    bool heading = false;                            ///< Use the shared section-heading type style.
    std::optional<std::string_view> display_label{}; ///< Compact text for a fully named action.
    std::optional<std::string> authored_caption{};   ///< Owned display value when semantics differ.
    bool right_to_left = false; ///< Use RTL base direction when shaping authored text.
    bool ellipsis = false;      ///< Mark clipped single-line labels.
    std::string locale{};       ///< Explicit locale for authored text.
};

/// @brief Show a resolved value on a referenced element in a private contextual preview.
struct localized_preview_caption
{
    ui::element_handle element;        ///< Existing element geometry to inspect.
    localization::resolved_text value; ///< Owned resolved text, locale and actual direction.
};

/// @brief A ready image binding on one element in the current document preview.
struct document_image_target
{
    ui::element_handle element; ///< Immutable preview target.
    std::uint64_t key;          ///< Renderer-local binding key.
};

/// @brief Shared output of hierarchy, toolbar, inspector, and preview arrangement.
struct panel_plan
{
    std::shared_ptr<const ui::palette> palette; ///< Chrome-only colors; preview unchanged.
    ui::layout_rect inspector{};                ///< Dedicated authoring inspector bounds.
    std::vector<ui::layout_rect> stone_frames;  ///< Workspace panel and ribbon perimeters.
    std::vector<control> controls;              ///< Insertion order, back to front.
    ui::layout_rect preview; ///< Clip and viewport for the isolated runtime tree.
    std::optional<ui::layout_extent> fitted_preview{}; ///< Read-only canvas fitted into its dock.
    std::optional<localized_preview_caption> localized_caption{}; ///< Preview-only text.
    ui::element_handle preview_selection{};         ///< Selected authored element in the Designer.
    std::vector<ui::layout_rect> semantic_outlines; ///< Clipped semantic bounds in the preview.
    ui::paint_snapshot shell;               ///< Authored editor background, panels and controls.
    std::optional<ui::paint_snapshot> tool; ///< Active authored contribution in the center.
    std::optional<std::vector<ui::paint_quad>>
        flow_preview{};                            ///< Composed Flow layers, back to front.
    std::vector<ui::paint_quad> inspector_preview; ///< Isolated material swatch geometry.
    std::shared_ptr<const renderer_content::image_data> inspector_pixels; ///< Sampled swatch.
    std::vector<document_image_target> document_images; ///< Resolved preview element keys.
    ui_images::image_frame document_pixels; ///< Decoded preview images retained across frames.
    bool show_focus = false; ///< Draw a keyboard focus indicator for the workspace shell.
};

/// @brief Named slots in the installed self-authored shell.
struct shell_areas
{
    ui::layout_rect hierarchy;    ///< Hierarchy display bounds.
    ui::layout_rect inspector;    ///< Inspector display bounds.
    ui::layout_rect preview;      ///< Preview and tool viewport bounds.
    bool native_controls = false; ///< Keep scalar Inspector commands in the workspace shell.
    std::size_t rows = hierarchy_page_size; ///< Available hierarchy rows at this height.
};

/// @brief Build chrome for the currently selected revision and viewport.
[[nodiscard]] panel_plan make_panels(const document_session& session, ui::layout_extent size,
                                     std::size_t page, std::string_view status,
                                     const shell_areas* shell = nullptr);
} // namespace atlas::editor
