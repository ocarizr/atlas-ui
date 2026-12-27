/** @file @brief Load typed tool catalogs without passing filesystem paths to Lua or UI. */
#include "tool_registry.hpp"
#include <array>
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
/// @brief Mount and publish each catalog as a complete origin.
tool_registry::tool_registry(const tool_roots& roots, jobs::job_system& jobs,
                             const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"editor.tools.discover", "editor"}};
    const std::array origins{roots.editor, roots.project};
    for (std::size_t i = 0; i < origins.size(); ++i)
    {
        if (!mount(origins[i], i == 0, jobs, sinks))
        {
            scope.fail();
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.tools",
                               "Invalid or unavailable editor tool catalog");
        }
    }
}

/// @brief Validate one optional origin and publish its complete set of tools atomically.
bool tool_registry::mount(const std::filesystem::path& directory, bool installed,
                          jobs::job_system& jobs, const diagnostics::services& sinks)
{
    if (directory.empty() || !document_exists(directory / "catalog.xml"))
    {
        return true;
    }

    std::error_code error;
    const auto catalog_path = std::filesystem::canonical(directory / "catalog.xml", error);
    if (error)
    {
        return false;
    }

    if (catalog_path.parent_path() != std::filesystem::canonical(directory, error) || error)
    {
        return false;
    }

    const auto bytes = read_editor_source(catalog_path, jobs, sinks);
    const auto parsed = assets::try_read_xml({bytes, "editor tool catalog"}, sinks);
    if (!parsed.has_value())
    {
        return false;
    }

    const auto& catalog = *parsed.value_if();
    const auto& records = catalog.document().records;
    if (records.size() > 128)
    {
        return false;
    }

    const std::array authorized{streaming::source_root{"tools", directory}};
    auto sources = streaming::prepare_loose_mount(catalog, authorized, sinks);
    if (!sources)
    {
        return false;
    }

    auto storage = std::make_unique<streaming::catalog_streamer>(
        jobs, catalog, std::move(*sources), streaming::streamer_limits{}, nullptr, sinks);
    if (!storage->valid())
    {
        return false;
    }

    std::vector<tool_entry> found;
    std::optional<tool_entry> shell;
    for (const auto& record : records)
    {
        if (!assets::is_ui(record.reference.type))
        {
            continue;
        }

        const auto name = std::filesystem::path{record.source.path}.stem().string();
        tool_entry entry{(installed ? "Editor: " : "Project: ") + name, record.reference,
                         storage.get()};
        if (installed && record.source.path == "shell.xml")
        {
            shell = std::move(entry);
        }
        else
        {
            found.push_back(std::move(entry));
        }
    }

    if (found.size() > 16)
    {
        return false;
    }

    tools_.reserve(tools_.size() + found.size());
    mounts_.push_back(std::move(storage));
    if (shell)
    {
        shell_ = std::move(shell);
    }

    for (auto& entry : found)
    {
        tools_.push_back(std::move(entry));
    }

    return true;
}

/// @brief Only the installed origin may define the editor shell.
const std::optional<tool_entry>& tool_registry::shell() const noexcept
{
    return shell_;
}

/// @brief Stable origin and catalog ID order defines the selector cycle.
std::span<const tool_entry> tool_registry::tools() const noexcept
{
    return tools_;
}
} // namespace atlas::editor
