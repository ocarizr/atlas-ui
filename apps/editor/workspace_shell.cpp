/** @file @brief Responsive logical geometry and bounded workspace YAML. */
#include "workspace_shell.hpp"
#include <algorithm>
#include <atlas/application/settings_yaml.hpp>
#include <atlas/input/text_entry.hpp>
#include <charconv>
#include <cmath>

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

/// @brief Reject unknown bits and non-finite splits in live and named layouts alike.
bool validate_docks(const dock_preferences& layout)
{
    if (layout.hidden > hidden_mask ||
        std::ranges::any_of(layout.fractions,
                            [](float value)
                            {
                                return !std::isfinite(value) || value < minimum || value > maximum;
                            }))
    {
        return false;
    }

    return true;
}

/// @brief Reuse the input field's single-line UTF-8 contract for persisted names.
bool validate_layout_name(std::string_view name)
{
    auto text = input::text_entry::bounded<layout_name_bytes>();
    if (name.empty() || name.front() == ' ' || name.back() == ' ' ||
        text.begin(name) != input::text_status::ok)
    {
        return false;
    }

    return true;
}

/// @brief Reject invalid workspace IDs, layouts and preset names.
bool validate(const workspace_preferences& preferences)
{
    if (static_cast<std::size_t>(preferences.active) >= workspace_names.size() ||
        preferences.ribbon >= ribbon_names.size())
    {
        return false;
    }

    for (const auto& layout : preferences.docks)
    {
        if (!validate_docks(layout))
        {
            return false;
        }
    }

    for (std::size_t index = 0; index < workspace_keys.size(); ++index)
    {
        for (const auto& [name, layout] : preferences.layouts(index))
        {
            if (!validate_layout_name(name))
            {
                return false;
            }

            if (!validate_docks(layout))
            {
                return false;
            }
        }
    }

    return true;
}

/// @brief Require all fixed keys exactly once. The YAML reader already rejects duplicates.
bool has_keys(const application::yaml_value& node, std::span<const char* const> expected)
{
    return node.is_mapping() && node.fields.size() == expected.size() &&
           std::ranges::all_of(expected,
                               [&](const auto* key)
                               {
                                   return node.find(key) != nullptr;
                               });
}

/// @brief Require complete numeric scalar consumption without locale-dependent coercion.
template <class T> bool number(const application::yaml_value& source, T& target)
{
    if (!source.scalar)
    {
        return false;
    }

    const auto& value = *source.scalar;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, target);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

/// @brief Decode the same dock row for a live layout or a preset.
bool read_docks(const application::yaml_value& row, dock_preferences& target)
{
    if (!row.is_sequence() || row.items.size() != dock_keys.size() + 1)
    {
        return false;
    }

    for (std::size_t i = 0; i < dock_keys.size(); ++i)
    {
        if (!number(row.items[i], target.fractions[i]))
        {
            return false;
        }
    }

    return number(row.items.back(), target.hidden);
}

/// @brief Decode each workspace's independent bookmarks and named layouts.
bool read_layouts(workspace_preferences& result, const application::yaml_value& root)
{
    const auto& docks = *root.find("docks");
    const auto* bookmarks = root.find("bookmarks");
    const auto* layouts = root.find("layouts");
    if (!has_keys(docks, workspace_keys) || (bookmarks && !has_keys(*bookmarks, workspace_keys)) ||
        (layouts && !has_keys(*layouts, workspace_keys)))
    {
        return false;
    }

    for (std::size_t i = 0; i < workspace_keys.size(); ++i)
    {
        const auto key = workspace_keys[i];
        if (!read_docks(*docks.find(key), result.docks[i]))
        {
            return false;
        }

        if (bookmarks)
        {
            const auto& entry = *bookmarks->find(key);
            const auto source = entry.text("source");
            const auto element = entry.text("element");
            if (entry.fields.size() != 2 || !source || !element)
            {
                return false;
            }

            result.bookmarks[i] = {std::string{*source}, std::string{*element}};
        }

        if (layouts)
        {
            const auto& presets = *layouts->find(key);
            if (!presets.is_mapping())
            {
                return false;
            }

            for (const auto& [name, row] : presets.fields)
            {
                if (!read_docks(row, result.layouts(i)[name]))
                {
                    return false;
                }
            }
        }
    }

    return true;
}

/// @brief Shortest round-trippable float text preserves exact splitter preferences.
std::string write_docks(const dock_preferences& layout)
{
    std::string row = "[";
    for (const auto fraction : layout.fractions)
    {
        std::array<char, 32> digits{};
        const auto formatted =
            std::to_chars(digits.data(), digits.data() + digits.size(), fraction);
        row.append(digits.data(), formatted.ptr);
        row += ", ";
    }

    return row + std::to_string(layout.hidden) + "]";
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
std::optional<workspace_preferences> parse_workspace_preferences(std::string_view bytes)
{
    if (bytes.size() > preference_bytes)
    {
        return {};
    }

    const auto root = application::read_yaml(bytes);
    constexpr std::array fields{"version", "workspace", "ribbon", "ribbon_collapsed",
                                "docks",   "bookmarks", "layouts"};
    unsigned version = 0;
    if (!root || !root->find("version") || !number(*root->find("version"), version) ||
        version < 1 || version > 4 ||
        !has_keys(*root, std::span{fields}.first(std::min(4U + version, 7U))))
    {
        return {};
    }

    workspace_preferences result;
    const auto key = root->text("workspace");
    if (!key)
    {
        return {};
    }

    const auto mode = std::ranges::find(workspace_keys, *key);
    const auto collapsed = root->text("ribbon_collapsed");
    if (mode == workspace_keys.end() || (collapsed != "true" && collapsed != "false") ||
        !number(*root->find("ribbon"), result.ribbon))
    {
        return {};
    }

    result.active = static_cast<workspace_mode>(mode - workspace_keys.begin());
    if (version < 4 && result.ribbon == old_layout_tab)
    {
        result.ribbon = view_tab;
    }

    result.ribbon_collapsed = collapsed == "true";
    if (!read_layouts(result, *root) || !validate(result))
    {
        return {};
    }

    return result;
}

/// @brief Emit stable workspace keys and full-precision dock proportions. Empty signals failure.
std::string write_workspace_preferences(const workspace_preferences& preferences)
{
    if (!validate(preferences))
    {
        return {};
    }

    std::string bytes = "version: 4\nworkspace: ";
    bytes += workspace_keys[static_cast<std::size_t>(preferences.active)];
    bytes += "\nribbon: " + std::to_string(preferences.ribbon) + "\nribbon_collapsed: ";
    bytes += preferences.ribbon_collapsed ? "true" : "false";
    bytes += "\ndocks:\n";
    std::string bookmarks = "bookmarks:\n";
    std::string layouts = "layouts:\n";
    for (std::size_t i = 0; i < workspace_keys.size(); ++i)
    {
        const auto prefix = "  " + std::string{workspace_keys[i]} + ":";
        bytes += prefix + " " + write_docks(preferences.docks[i]) + "\n";
        const auto& bookmark = preferences.bookmarks[i];
        bookmarks += prefix + "\n    source: " + application::quote_yaml(bookmark.source) +
                     "\n    element: " + application::quote_yaml(bookmark.element) + "\n";
        layouts += prefix + (preferences.layouts(i).empty() ? " {}\n" : "\n");
        for (const auto& [name, layout] : preferences.layouts(i))
        {
            layouts += "    " + application::quote_yaml(name) + ": " + write_docks(layout) + "\n";
        }
    }

    bytes += bookmarks + layouts;
    if (bytes.size() > preference_bytes || !application::read_yaml(bytes))
    {
        return {};
    }

    return bytes;
}
} // namespace atlas::editor
