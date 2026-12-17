/** @file @brief Folder, filter and transaction controls for the workspace Content Browser. */
#include "asset_panel.hpp"
#include <algorithm>
#include <ranges>
#include <set>

namespace atlas::editor
{
namespace
{
constexpr float row_height = 24; ///< Height reserved for one dock row.
constexpr std::array<float, 4> button_color{
    0.14F, 0.21F, 0.30F, 1}; ///< Fallback control color when chrome has no palette.

/// @brief Return the final component of a browser path.
std::string_view filename(std::string_view path)
{
    return path.substr(path.find_last_of('/') + 1);
}

/// @brief Return the enclosing folder within the browser.
std::string_view parent(std::string_view path)
{
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/// @brief Registered records keep their catalog type even for legacy raw extensions.
struct browser_row
{
    std::string label;   ///< Visible row description.
    std::string command; ///< Command for folders, chips, and status rows.
    const assets::asset_record* record =
        nullptr;          ///< Borrowed catalog metadata for registered rows.
    bool missing = false; ///< The source was absent from a complete scan.
};

/// @brief Place controls in dock-local coordinates and keep label styling consistent.
struct dock_view
{
    panel_plan& plan;       ///< Shared plan receiving the controls.
    ui::layout_rect bounds; ///< Viewport reserved for the dock.

    /// @brief Return the usable width after the dock insets.
    float width() const
    {
        return bounds.width - 8;
    }

    /// @brief Append an actionable control at dock-local coordinates.
    void button(float x, float y, float w, std::string label, control_action action,
                bool enabled = true) const
    {
        plan.controls.push_back({.bounds = {bounds.x + 4 + x, bounds.y + y, w, row_height - 2},
                                 .color = button_color,
                                 .label = std::move(label),
                                 .action = std::move(action),
                                 .enabled = enabled});
    }

    /// @brief Route a dock action by its command token.
    void command(float x, float y, float w, std::string label, std::string target,
                 bool enabled = true) const
    {
        button(x, y, w, std::move(label), {control_kind::assets_content, std::move(target)},
               enabled);
    }

    /// @brief Add a passive label to one row.
    void note(float y, std::string label) const
    {
        plan.controls.push_back({{bounds.x + 4, bounds.y + y, width(), row_height - 2},
                                 {0, 0, 0, 0},
                                 std::move(label)});
    }
};

/// @brief Show asset types as paginated checkbox controls.
void append_type_filters(const dock_view& dock, const content_types& types, std::size_t& page)
{
    const auto width = dock.width();
    const auto rows_available = static_cast<std::size_t>((dock.bounds.height - 76) / row_height);
    const auto columns = static_cast<std::size_t>(std::max(1.F, width / 116));
    const auto slots = columns * std::max(std::size_t{1}, rows_available);
    const auto pages = (content_type_count + slots - 1) / slots;
    page %= pages;
    dock.note(52, "Asset types");
    if (pages > 1)
    {
        dock.command(width - 70, 52, 70, "More types", "filter-page");
    }

    const float column_width = width / static_cast<float>(columns);
    for (std::size_t index = 0; index < slots && page * slots + index < content_type_count; ++index)
    {
        const auto value = page * slots + index;
        const auto type = std::string{assets::format_type(static_cast<assets::asset_type>(value))};
        const auto row = index / columns;
        const bool checked = types.test(value);
        dock.command(static_cast<float>(index % columns) * column_width,
                     76 + static_cast<float>(row) * row_height, column_width - 3,
                     (checked ? "[x] " : "[ ] ") + type, "type:" + type);
        dock.plan.controls.back().role = accessibility::role::checkbox;
        dock.plan.controls.back().selected = checked;
    }
}

/// @brief Show navigable ancestors or a compact Up control.
void append_breadcrumb(const dock_view& dock, std::string_view folder)
{
    const auto width = dock.width();
    const auto crumbs_width = width - 68;
    const auto crumb_slots = static_cast<std::size_t>(std::max(1.F, crumbs_width / 90));
    std::vector<std::string_view> crumbs;
    for (std::string_view crumb = folder; !crumb.empty(); crumb = parent(crumb))
    {
        crumbs.push_back(crumb);
    }

    crumbs.push_back({});
    if (crumbs.size() > crumb_slots)
    {
        crumbs.resize(std::max(std::size_t{1}, crumb_slots - 1));
        if (crumb_slots > 1)
        {
            crumbs.push_back({});
        }
    }

    const auto crumb_width = crumbs_width / static_cast<float>(crumbs.size());
    float x = 0;
    for (const auto crumb : crumbs | std::views::reverse)
    {
        if (crumb_slots == 1 && !folder.empty())
        {
            dock.command(x, 52, crumb_width - 3, "Up", "folder:" + std::string{parent(crumb)});
        }
        else
        {
            dock.command(x, 52, crumb_width - 3,
                         crumb.empty() ? "Assets" : std::string{filename(crumb)},
                         "folder:" + std::string{crumb});
        }

        dock.plan.controls.back().help = "Assets/" + std::string{crumb};
        x += crumb_width;
    }

    dock.command(width - 64, 52, 64, "Next", "next");
}

/// @brief Combine loose and registered sources with folder and query filters.
std::vector<browser_row> collect_rows(const content_listing& files, const content_query& query,
                                      std::string_view folder,
                                      std::span<const assets::asset_record> records,
                                      std::string_view status)
{
    std::vector<browser_row> folders;
    std::set<std::string, std::less<>> registered;
    std::set<std::string, std::less<>> present;
    for (const auto& entry : files.entries)
    {
        if (entry.directory && parent(entry.path) == folder)
        {
            folders.push_back({std::string{filename(entry.path)} + "/", "folder:" + entry.path});
        }
        else if (!entry.directory)
        {
            present.insert(fold_content_name(entry.path));
        }
    }

    std::ranges::sort(folders, {}, &browser_row::label);
    std::vector<browser_row> rows;
    if (!status.empty() && status != "Ready")
    {
        rows.push_back({std::string{status}, "dismiss-status"});
    }

    if (!query.names.empty())
    {
        rows.push_back({query.names + " x", "clear-names"});
    }

    for (std::size_t index = 0; index < content_type_count; ++index)
    {
        if (query.types.test(index))
        {
            const auto type =
                std::string{assets::format_type(static_cast<assets::asset_type>(index))};
            rows.push_back({type + " x", "type:" + type});
        }
    }

    const bool searching = query.types.any() || !query.names.empty();
    if (!searching)
    {
        rows.insert(rows.end(), folders.begin(), folders.end());
    }

    const auto first_file = rows.size();
    for (const auto& item : records)
    {
        const auto path = item.source.root + "/" + item.source.path;
        const auto folded = fold_content_name(path);
        registered.insert(folded);
        if (content_in_folder(path, folder) && query.matches(item.reference.type, filename(path)))
        {
            rows.push_back({path, {}, &item, !files.truncated && !present.contains(folded)});
        }
    }

    for (const auto& entry : files.entries)
    {
        if (entry.directory || registered.contains(fold_content_name(entry.path)))
        {
            continue;
        }

        const auto type =
            content_root_type(std::string_view{entry.path}.substr(0, entry.path.find('/')));
        if (query.matches(type, filename(entry.path)))
        {
            rows.push_back(
                {(supports_content_source(type, content_file_path(entry.path)) ? "Unregistered: "
                                                                               : "Unsupported: ") +
                     entry.path,
                 {}});
        }
    }

    if (searching && rows.size() == first_file)
    {
        rows.push_back({"No matching files", {}});
    }

    if (searching)
    {
        rows.insert(rows.end(), folders.begin(), folders.end());
    }

    if (files.truncated)
    {
        rows.push_back({"File listing limited. Open a subfolder to continue.", {}});
    }

    return rows;
}
} // namespace

/// @brief Compose search, menus, and import state for the dock.
void asset_panel::append_dock(panel_plan& plan, ui::layout_rect bounds)
{
    if (bounds.width < 150 || bounds.height < 100)
    {
        return;
    }

    const dock_view dock{plan, bounds};
    const auto width = dock.width();
    if (materials_.creating())
    {
        dock.note(28, "Create material in the Inspector");
        dock.command(0, 52, 100, "Cancel", "material/back");
        return;
    }

    if (shader_name_)
    {
        dock.note(28, status_.empty() ? "Destination: Assets/" + folder_ : status_);
        dock.button(0, 52, width, "Shader name: " + std::string{shader_name_->value()},
                    {control_kind::assets_search, "shader-name"});
        dock.command(0, 76, 68, "Cancel", "cancel-shader");
        dock.command(72, 76, 68, "Create", "confirm-shader", !shader_name_->value().empty());
        return;
    }

    const float search_width = width - 92;
    dock.button(0, 28, search_width, "Search: " + std::string{dock_query_.value()},
                {control_kind::assets_search, {}});
    dock.plan.controls.back().help = "Names, type:, name:, name-glob: and name-regex:";
    dock.command(search_width + 4, 28, 56, "Filters", "filters");
    dock.command(width - 28, 28, 28, "+", "add", !repository_.busy() && !import_);

    if (import_ || (!active_import_.empty() && repository_.busy()))
    {
        dock.command(0, 52, 68, "Cancel", "cancel-import");
        if (import_)
        {
            dock.command(72, 52, 76, "Import", "confirm-import");
            const auto path = import_->destination.u8string();
            dock.note(76, "Destination: " + std::string{path.begin(), path.end()});
        }
        else
        {
            dock.note(76, status_);
        }

        return;
    }

    if (menu_ == content_menu::add)
    {
        const float column = width / 3;
        dock.command(0, 52, column - 3, "Import external asset", "pick-import", !folder_.empty());
        const bool material_folder = folder_ == "material" || folder_.starts_with("material/");
        dock.command(column, 52, column - 3, "Create material", "create-material", material_folder);
        dock.plan.controls.back().help =
            material_folder ? "Create a shared material asset" : "Open a material folder first";
        const bool shader_folder = folder_ == "shader" || folder_.starts_with("shader/");
        dock.command(2 * column, 52, column, "Create shader", "create-shader", shader_folder);
        dock.plan.controls.back().help =
            shader_folder ? "Create an Atlas UI HLSL source" : "Open a shader folder first";
        if (folder_.empty())
        {
            dock.note(76, "Open a type folder to choose an import destination");
        }
        else
        {
            dock.note(76, "Destination: Assets/" + folder_);
        }

        return;
    }

    if (!content_query_.error.empty())
    {
        dock.note(52, content_query_.error);
        dock.command(0, 76, 92, "Clear search", "clear-query");
        return;
    }

    if (menu_ == content_menu::filters)
    {
        append_type_filters(dock, content_query_.types, filter_page_);
        return;
    }

    append_content_results(plan, bounds);
}

/// @brief Append the breadcrumb, history controls, and result page.
void asset_panel::append_content_results(panel_plan& plan, ui::layout_rect bounds)
{
    const dock_view dock{plan, bounds};
    const auto width = dock.width();
    append_breadcrumb(dock, folder_);

    if (!files_)
    {
        try
        {
            files_ = list_editor_content(root_, folder_, repository_.project_layout());
        }
        catch (const std::exception& error)
        {
            dock.note(76, error.what());
            return;
        }
    }

    float y = 76;
    if (bounds.height >= y + 2 * row_height)
    {
        const bool shader = selected_ && selected_->type == assets::asset_type::shader;
        const float column = width / (shader ? 5.F : 4.F);
        dock.button(0, y, column - 3, shader ? "Open source" : "Open UI",
                    {control_kind::assets_open, {}},
                    selected_ && (shader ? has_code_project() : assets::is_ui(selected_->type)));
        dock.command(column, y, column - 3, "Move", "move", selected_ && !repository_.busy());
        dock.button(2 * column, y, column - 3, "Undo", {control_kind::assets_undo, {}},
                    !repository_.busy());
        dock.button(3 * column, y, column, "Redo", {control_kind::assets_redo, {}},
                    !repository_.busy());
        if (shader)
        {
            dock.button(4 * column, y, column, "Refresh", {control_kind::assets_refresh, {}},
                        !repository_.busy());
            dock.plan.controls.back().help = "Validate the saved shader source for preview";
        }

        y += row_height;
    }

    const auto rows = collect_rows(*files_, content_query_, folder_, catalog_records(), status_);
    const auto per_page = static_cast<std::size_t>(std::max(1.F, (bounds.height - y) / row_height));
    const auto pages = std::max(std::size_t{1}, (rows.size() + per_page - 1) / per_page);
    content_page_ %= pages;
    for (std::size_t index = content_page_ * per_page;
         index < rows.size() && index < (content_page_ + 1) * per_page; ++index, y += row_height)
    {
        const auto& row = rows[index];
        if (row.record)
        {
            append_asset_row(plan, {bounds.x + 4, bounds.y + y, width, row_height - 2}, *row.record,
                             row.missing, row.label);
        }
        else if (!row.command.empty())
        {
            dock.command(0, y, width, row.label, row.command);
        }
        else
        {
            dock.note(y, row.label);
        }
    }
}
} // namespace atlas::editor
