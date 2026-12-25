/** @file @brief Responsive logical geometry and bounded workspace YAML. */
#include "workspace_shell.hpp"
#include <algorithm>
#include <atlas/input/text_entry.hpp>
#include <cmath>
#include <yaml-cpp/yaml.h>

namespace atlas::editor
{
namespace
{
constexpr float gap = 6;         ///< Logical splitter thickness.
constexpr float minimum = 0.10F; ///< Smallest persisted split proportion.
constexpr float maximum = 0.75F; ///< Largest persisted split proportion.
constexpr unsigned hidden_mask = (1U << (dock_names.size() + 1)) - 1U; ///< Known collapse bits.
constexpr std::size_t view_tab = 3;       ///< Current home of the layout controls.
constexpr std::size_t old_layout_tab = 4; ///< Layout tab in earlier version-one preferences.
constexpr auto preference_bytes = std::size_t{128} * 1024; ///< Bound the complete preference file.

/// @brief Preferred minimum logical sizes on each side of a split.
struct pane_limits
{
    float minimum;   ///< Preferred minimum for the first pane.
    float remainder; ///< Preferred minimum for the remaining pane.
};

/// @brief Split the available space without introducing negative sizes in small windows.
float pane(float available, float fraction, pane_limits limits)
{
    const auto lower = std::min(limits.minimum, available * 0.5F);
    const auto upper = available - std::min(limits.remainder, available * 0.5F);
    return std::clamp(available * fraction, lower, upper);
}

/// @brief Require all of the fixed version keys exactly once.
void require_keys(const YAML::Node& node, std::span<const char* const> expected)
{
    if (!node.IsMap() || node.size() != expected.size() ||
        std::ranges::any_of(expected,
                            [&](const auto* key)
                            {
                                return !node[key].IsDefined();
                            }))
    {
        throw std::invalid_argument("Invalid workspace preference keys");
    }
}

/// @brief Read stable bookmarks without interpreting them as commands to open files.
void read_bookmarks(workspace_preferences& result, const YAML::Node& bookmarks)
{
    require_keys(bookmarks, workspace_keys);
    constexpr std::array fields{"source", "element"};
    for (std::size_t index = 0; index < result.bookmarks.size(); ++index)
    {
        const auto row = bookmarks[workspace_keys[index]];
        require_keys(row, fields);
        result.bookmarks[index] = {row["source"].as<std::string>(),
                                   row["element"].as<std::string>()};
    }
}

/// @brief Reject unknown bits and non-finite splits in live and named layouts alike.
void validate_docks(const dock_preferences& layout)
{
    if (layout.hidden > hidden_mask ||
        std::ranges::any_of(layout.fractions,
                            [](float value)
                            {
                                return !std::isfinite(value) || value < minimum || value > maximum;
                            }))
    {
        throw std::invalid_argument("Invalid workspace dock bounds");
    }
}

/// @brief Reuse the input field's single-line UTF-8 contract for persisted names.
void validate_layout_name(std::string_view name)
{
    auto text = input::text_entry::bounded<layout_name_bytes>();
    if (name.empty() || name.front() == ' ' || name.back() == ' ' ||
        text.begin(name) != input::text_status::ok)
    {
        throw std::invalid_argument("Expected a nonempty, trimmed layout name");
    }
}

/// @brief Reject invalid workspace IDs, layouts and preset names.
void validate(const workspace_preferences& preferences)
{
    if (static_cast<std::size_t>(preferences.active) >= workspace_names.size() ||
        preferences.ribbon >= ribbon_names.size())
    {
        throw std::invalid_argument("Unknown workspace or ribbon tab");
    }

    for (const auto& layout : preferences.docks)
    {
        validate_docks(layout);
    }

    for (std::size_t index = 0; index < workspace_keys.size(); ++index)
    {
        for (const auto& [name, layout] : preferences.layouts(index))
        {
            validate_layout_name(name);
            validate_docks(layout);
        }
    }
}

/// @brief Decode the same dock row for a live layout or a preset.
dock_preferences read_docks(const YAML::Node& row)
{
    if (!row.IsSequence() || row.size() != dock_keys.size() + 1)
    {
        throw std::invalid_argument("Invalid workspace dock preference row");
    }

    dock_preferences target;
    for (std::size_t dock = 0; dock < dock_keys.size(); ++dock)
    {
        target.fractions[dock] = row[dock].as<float>();
    }

    target.hidden = row[dock_keys.size()].as<unsigned>();
    return target;
}

/// @brief Read the exact per-workspace maps, rejecting ambiguous names.
void read_layouts(workspace_preferences& result, const YAML::Node& layouts)
{
    require_keys(layouts, workspace_keys);
    for (std::size_t index = 0; index < workspace_keys.size(); ++index)
    {
        const auto presets = layouts[workspace_keys[index]];
        if (!presets.IsMap())
        {
            throw std::invalid_argument("Expected a map of named workspace layouts");
        }

        for (const auto& preset : presets)
        {
            if (!result.layouts(index)
                     .emplace(preset.first.as<std::string>(), read_docks(preset.second))
                     .second)
            {
                throw std::invalid_argument("Duplicate workspace layout name");
            }
        }
    }
}

/// @brief Emit a compact row with full-precision fractions.
YAML::Node write_docks(const dock_preferences& layout)
{
    YAML::Node row{YAML::NodeType::Sequence};
    row.SetStyle(YAML::EmitterStyle::Flow);
    for (const auto fraction : layout.fractions)
    {
        row.push_back(fraction);
    }

    row.push_back(layout.hidden);
    return row;
}
} // namespace

/// @brief Test the persisted dock bit independently of viewport size.
bool dock_preferences::collapsed(workspace_dock dock) const noexcept
{
    return (hidden & (1U << static_cast<unsigned>(dock))) != 0;
}

/// @brief Preserve the split proportion when changing visibility.
void dock_preferences::toggle(workspace_dock dock) noexcept
{
    hidden ^= 1U << static_cast<unsigned>(dock);
}

/// @brief Offer contextual tabs only when the active surface supplies their commands.
bool workspace_preferences::ribbon_available(std::size_t tab) const noexcept
{
    switch (tab)
    {
        case 1:
            return active == workspace_mode::designer;
        case view_tab:
            return active == workspace_mode::designer || active == workspace_mode::accessibility;
        default:
            return tab < ribbon_names.size();
    }
}

/// @brief Recover a usable tab after loading a saved layout or switching workspaces.
void workspace_preferences::restore_ribbon_context() noexcept
{
    if (!ribbon_available(ribbon))
    {
        ribbon = 2;
    }
}

/// @brief Bound the side docks before subdividing the left and bottom regions.
workspace_regions arrange_workspace(ui::layout_rect area, const dock_preferences& preferences)
{
    const auto& sizes = preferences.fractions;
    const bool left_visible = !preferences.collapsed(workspace_dock::left) && area.width >= 480;
    const bool right_visible =
        !preferences.collapsed(workspace_dock::inspector) && area.width >= 360;
    const bool content_open = !preferences.collapsed(workspace_dock::content);
    const bool animations_open = !preferences.collapsed(workspace_dock::animations);
    const bool bottom_visible = !preferences.collapsed(workspace_dock::bottom) &&
                                (content_open || animations_open) && area.height >= 220;
    const auto side_gaps = (left_visible ? gap : 0.F) + (right_visible ? gap : 0.F);
    const auto horizontal = std::max(0.F, area.width - side_gaps);
    const auto left = left_visible ? pane(horizontal, sizes[0], {132, 300}) : 0;
    const auto right =
        right_visible ? pane(horizontal - left,
                             sizes[1] * horizontal / std::max(1.F, horizontal - left), {148, 140})
                      : 0;
    const auto bottom = bottom_visible ? pane(area.height - gap, sizes[2], {100, 120}) : 0;
    const auto top = area.height - (bottom_visible ? bottom + gap : 0);
    const auto library =
        left_visible && !preferences.collapsed(workspace_dock::library) && top >= 82
            ? pane(top - gap, sizes[3], {34, 42})
            : 0;
    const auto hierarchy_y = area.y + (library > 0 ? library + gap : 0);
    const auto preview_x = area.x + (left_visible ? left + gap : 0);
    const auto right_x = area.x + area.width - right;
    const auto bottom_y = area.y + area.height - bottom;
    const auto content = !bottom_visible || !content_open ? 0
                         : !animations_open || area.width < 320
                             ? area.width
                             : pane(area.width - gap, sizes[4], {150, 150});
    const auto animations_x = area.x + content + (content > 0 && content < area.width ? gap : 0);
    workspace_regions result{
        .surface = area,
        .preview = {preview_x, area.y, horizontal - left - right, top},
        .library = {area.x, area.y, left, library},
        .hierarchy = {area.x, hierarchy_y, left, area.y + top - hierarchy_y},
        .inspector = {right_x, area.y, right, top},
        .content = {area.x, bottom_y, content, bottom},
        .animations = {animations_x, bottom_y, area.x + area.width - animations_x, bottom}};
    if (left_visible)
    {
        result.splitters[0] = {area.x + left, area.y, gap, top};
    }

    if (right_visible)
    {
        result.splitters[1] = {right_x - gap, area.y, gap, top};
    }

    if (bottom_visible)
    {
        result.splitters[2] = {area.x, bottom_y - gap, area.width, gap};
    }

    if (library > 0)
    {
        result.splitters[3] = {area.x, area.y + library, left, gap};
    }

    if (content > 0 && content < area.width)
    {
        result.splitters[4] = {area.x + content, bottom_y, gap, bottom};
    }

    return result;
}

/// @brief Decode one complete versioned document before publishing any workspace state.
workspace_preferences parse_workspace_preferences(std::string_view bytes)
{
    if (bytes.size() > preference_bytes)
    {
        throw std::invalid_argument("Workspace preferences exceed 128 KiB");
    }

    try
    {
        const auto all = YAML::LoadAll(std::string{bytes});
        constexpr std::array fields{"version", "workspace", "ribbon", "ribbon_collapsed", "docks"};
        if (all.size() != 1)
        {
            throw std::invalid_argument("Expected one workspace preferences document");
        }

        const auto& root = all.front();
        const auto version = root["version"].as<unsigned>();
        constexpr std::array bookmark_fields{"version",          "workspace", "ribbon",
                                             "ribbon_collapsed", "docks",     "bookmarks"};
        constexpr std::array current_fields{"version", "workspace", "ribbon", "ribbon_collapsed",
                                            "docks",   "bookmarks", "layouts"};
        if (version == 1)
        {
            require_keys(root, fields);
        }
        else if (version == 2)
        {
            require_keys(root, bookmark_fields);
        }
        else if (version == 3 || version == 4)
        {
            require_keys(root, current_fields);
        }
        else
        {
            throw std::invalid_argument("Unsupported workspace preferences version");
        }

        workspace_preferences result;
        const auto key = root["workspace"].as<std::string>();
        const auto mode = std::ranges::find(workspace_keys, key);
        if (mode == workspace_keys.end())
        {
            throw std::invalid_argument("Unknown workspace preference");
        }

        result.active = static_cast<workspace_mode>(mode - workspace_keys.begin());
        result.ribbon = root["ribbon"].as<std::size_t>();
        if (version < 4 && result.ribbon == old_layout_tab)
        {
            result.ribbon = view_tab;
        }

        result.ribbon_collapsed = root["ribbon_collapsed"].as<bool>();
        const auto docks = root["docks"];
        require_keys(docks, workspace_keys);
        for (std::size_t index = 0; index < result.docks.size(); ++index)
        {
            result.docks[index] = read_docks(docks[workspace_keys[index]]);
        }

        if (version >= 2)
        {
            read_bookmarks(result, root["bookmarks"]);
        }

        if (version >= 3)
        {
            read_layouts(result, root["layouts"]);
        }

        validate(result);
        return result;
    }
    catch (const YAML::Exception& error)
    {
        throw std::invalid_argument(error.what());
    }
}

/// @brief Emit stable workspace keys and full-precision dock proportions.
std::string write_workspace_preferences(const workspace_preferences& preferences)
{
    validate(preferences);
    YAML::Node root;
    root["version"] = 4;
    root["workspace"] = workspace_keys[static_cast<std::size_t>(preferences.active)];
    root["ribbon"] = preferences.ribbon;
    root["ribbon_collapsed"] = preferences.ribbon_collapsed;
    for (std::size_t index = 0; index < preferences.docks.size(); ++index)
    {
        root["docks"][workspace_keys[index]] = write_docks(preferences.docks[index]);
        const auto& bookmark = preferences.bookmarks[index];
        auto target = root["bookmarks"][workspace_keys[index]];
        target["source"] = bookmark.source;
        target["element"] = bookmark.element;
        YAML::Node presets{YAML::NodeType::Map};
        for (const auto& [name, layout] : preferences.layouts(index))
        {
            presets[name] = write_docks(layout);
        }

        root["layouts"][workspace_keys[index]] = presets;
    }

    auto bytes = YAML::Dump(root) + '\n';
    if (bytes.size() > preference_bytes)
    {
        throw std::invalid_argument("Workspace preferences exceed 128 KiB");
    }

    return bytes;
}
} // namespace atlas::editor
