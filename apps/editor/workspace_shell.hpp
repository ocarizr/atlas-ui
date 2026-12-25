/** @file @brief Portable workspace preferences and dock arrangement for the editor shell. */
#pragma once
#include "panels.hpp"
#include <map>
#include <optional>
#include <vector>

namespace atlas::editor
{
/// @brief Stable shell destinations, independent from document and preview session identities.
enum class workspace_mode : std::uint8_t
{
    designer,     ///< Viewport UI authoring.
    flow,         ///< Independent navigation graph.
    view_models,  ///< ViewModel schema workspace.
    localization, ///< Translation workspace.
    accessibility ///< Semantic inspection and authoring.
};

/// @brief Five splitters with one independently collapsible region per splitter.
enum class workspace_dock : std::uint8_t
{
    left,      ///< Full library and hierarchy column.
    inspector, ///< Contextual inspector column.
    bottom,    ///< Full-width lower dock.
    library,   ///< Element library inside the left column.
    content,   ///< Content Browser inside the lower dock.
    animations ///< Animation timeline inside the lower dock.
};

/// @brief User-facing workspace names in enum order.
inline constexpr std::array workspace_names{"UI Designer", "Flow", "ViewModels", "Localization",
                                            "Accessibility"};
/// @brief Stable keys independent of the corresponding workspace captions.
inline constexpr std::array workspace_keys{"designer", "flow", "viewmodels", "localization",
                                           "accessibility"};
/// @brief Labels for the five adjustable splits.
inline constexpr std::array dock_names{"Left dock", "Inspector", "Bottom dock", "Element Library",
                                       "Content Browser"};
/// @brief Serialized split order.
inline constexpr std::array dock_keys{"left", "inspector", "bottom", "library", "content"};
/// @brief Primary and contextual ribbon tab captions.
inline constexpr std::array ribbon_names{"File", "Edit", "Workspace", "View", "Project"};

/// @brief Relative pane sizes survive display changes without overwriting the desired layout.
struct dock_preferences
{
    /// @brief Desired proportional splits in dock order.
    std::array<float, dock_names.size()> fractions{0.22F, 0.24F, 0.28F, 0.50F, 0.50F};
    unsigned hidden = 0; ///< Independent collapse bits in workspace_dock order.
    [[nodiscard]] bool collapsed(workspace_dock dock) const noexcept; ///< Desired visibility.
    void toggle(workspace_dock dock) noexcept; ///< Change visibility without discarding size.
    bool operator==(const dock_preferences&) const = default; ///< Exact persistence comparison.
};

/// @brief Exact, trimmed names in display order for one workspace.
using named_layouts = std::map<std::string, dock_preferences, std::less<>>;
inline constexpr std::size_t layout_name_bytes = 64; ///< Maximum UTF-8 bytes per name.

/// @brief Last selection in a workspace, independent of live tab handles.
struct workspace_bookmark
{
    std::string source;  ///< UTF-8 path of a host-opened document.
    std::string element; ///< Stable authored element ID when the workspace owns one.
    bool operator==(const workspace_bookmark&) const = default; ///< Skip unchanged checkpoints.
};

/// @brief Per-user shell preferences, written atomically before becoming active.
struct workspace_preferences
{
    workspace_mode active = workspace_mode::designer; ///< Last directly selected workspace.
    std::size_t ribbon = 0;                           ///< Last directly selected ribbon group.
    bool ribbon_collapsed = false;                    ///< Hide group commands while retaining tabs.
    std::array<dock_preferences, workspace_names.size()> docks{}; ///< One profile per workspace.
    std::array<workspace_bookmark, workspace_names.size()> bookmarks{};  ///< One target per mode.
    bool operator==(const workspace_preferences&) const = default;       ///< Skip unchanged writes.
    [[nodiscard]] bool ribbon_available(std::size_t tab) const noexcept; ///< Nonempty groups.
    void restore_ribbon_context() noexcept; ///< Fall back to the stable workspace picker.

    /// @brief Read the named arrangements for one workspace.
    [[nodiscard]] const named_layouts& layouts(std::size_t index) const
    {
        return layouts_.at(index);
    }

    /// @brief Edit a workspace's named arrangements without changing the workspace count.
    [[nodiscard]] named_layouts& layouts(std::size_t index)
    {
        return layouts_.at(index);
    }

  private:
    /// @brief Move all maps as a unit because moving individual MSVC maps can allocate.
    std::vector<named_layouts> layouts_ = std::vector<named_layouts>(workspace_names.size());
};

/// @brief Final logical regions and splitter hit rectangles for one workspace.
struct workspace_regions
{
    ui::layout_rect surface{};    ///< Client area available below the ribbon and tabs.
    ui::layout_rect preview{};    ///< Center viewport.
    ui::layout_rect library{};    ///< Upper left pane.
    ui::layout_rect hierarchy{};  ///< Lower left pane.
    ui::layout_rect inspector{};  ///< Full-height right pane above the bottom dock.
    ui::layout_rect content{};    ///< Content Browser in the bottom dock.
    ui::layout_rect animations{}; ///< Animation timeline in the bottom dock.
    std::array<ui::layout_rect, dock_names.size()> splitters{}; ///< Visible splitter hit regions.
};

/// @brief Arrange one responsive dock profile in logical units.
[[nodiscard]] workspace_regions arrange_workspace(ui::layout_rect surface,
                                                  const dock_preferences& preferences);
/// @brief Validate the complete YAML document before returning a preference candidate.
[[nodiscard]] std::optional<workspace_preferences>
parse_workspace_preferences(std::string_view bytes);
/// @brief Serialize a complete validated preference candidate.
[[nodiscard]] std::string write_workspace_preferences(const workspace_preferences& preferences);
} // namespace atlas::editor
