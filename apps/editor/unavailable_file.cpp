/** @file @brief SDK-free editor retains model tests without a filesystem backend. */
#include "document_file.hpp"
#include "editor_clipboard.hpp"
#include "project_commands.hpp"

namespace atlas::editor
{
/// @brief Keep portable authoring available without a platform clipboard.
editor_clipboard native_editor_clipboard()
{
    return {};
}

/// @brief SDK-free builds do not invent a writable user configuration directory.
std::filesystem::path editor_preferences_path()
{
    return {};
}

/// @brief Report unavailable native persistence without opening any source.
bool write_editor_source(const std::filesystem::path&, std::string_view, bool)
{
    return {};
}

/// @brief Match the native workspace adapter while retaining explicit unavailable outcomes.
document_storage make_document_storage(jobs::job_system& jobs, diagnostics::services sinks)
{
    (void)jobs;
    (void)sinks;
    return {};
}

/// @brief No filesystem backend is available in the SDK-free profile.
bool remove_document(const std::filesystem::path&)
{
    return {};
}

/// @brief No installed platform tools are available in the SDK-free profile.
std::filesystem::path installed_tools_root()
{
    return {};
}

/// @brief Report an unavailable platform filesystem service.
bool document_exists(const std::filesystem::path&)
{
    return {};
}

/// @brief Report an unavailable platform filesystem service.
std::string read_editor_source(const std::filesystem::path&, jobs::job_system&,
                               const diagnostics::services&)
{
    return {};
}

/// @brief Report an unavailable platform filesystem service.
std::optional<ui_content::document> open_document(const std::filesystem::path&, jobs::job_system&,
                                                  const diagnostics::services&)
{
    return {};
}

/// @brief Report an unavailable platform filesystem service.
bool save_document(const std::filesystem::path&, const ui_content::document&,
                   const diagnostics::services&)
{
    return {};
}

/// @brief Native icon browsing is unavailable.
std::optional<std::filesystem::path> choose_project_icon()
{
    return {};
}
} // namespace atlas::editor
