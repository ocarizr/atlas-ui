/** @file @brief Constrain project document reads, saves, and recovery to UI source roots. */
#include "project_editor.hpp"

namespace atlas::editor
{
/// @brief Require a project document path to belong to a UI source root.
std::filesystem::path project_document_path(const application::project_descriptor& project,
                                            const std::filesystem::path& path)
{
    const auto requested = path.is_absolute() ? path : project.root() / path;
    const auto actual = application::authorize_project_path(project.root(), requested);
    for (const auto key : {"ui", "menu", "submenu", "popup", "widget"})
    {
        const auto relative = actual.lexically_relative(project.source_root(key));
        if (!relative.empty() && relative != "." && !relative.has_root_path() &&
            *relative.begin() != "..")
        {
            return actual;
        }
    }

    throw std::invalid_argument("Project document must be inside a UI source root");
}

/// @brief Authorize both document and recovery I/O at the editor boundary.
document_storage make_project_document_storage(const application::project_descriptor& project,
                                               jobs::job_system& jobs,
                                               const diagnostics::services& sinks)
{
    // The editor host retains the selected descriptor until all callbacks retire.
    auto storage = make_document_storage(jobs, sinks);
    storage.read = [&project, read = std::move(storage.read)](const auto& path)
    {
        return read(project_document_path(project, path));
    };
    storage.write =
        [&project, write = std::move(storage.write)](const auto& path, const auto& value)
    {
        write(project_document_path(project, path), value);
    };
    storage.remove = [&project, remove = std::move(storage.remove)](const auto& path)
    {
        remove(project_document_path(project, path));
    };
    storage.exists = [&project, exists = std::move(storage.exists)](const auto& path)
    {
        return exists(project_document_path(project, path));
    };
    return storage;
}
} // namespace atlas::editor
