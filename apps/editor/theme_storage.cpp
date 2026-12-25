/** @file @brief Read user preferences via the streamer; write with durable atomic replacement. */
#include "theme_storage.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
/// @brief Missing preferences retain the preset; invalid bytes are logged and never rewritten.
void open_theme_preferences(editor_theme& theme, jobs::job_system& jobs,
                            const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"editor.theme.open", "editor"}};
    const auto path = editor_preferences_path();
    if (path.empty())
    {
        return;
    }

    if (document_exists(path))
    {
        const auto source = parse_theme_preferences(read_editor_source(path, jobs, sinks));
        if (!source || !theme.configure(*source))
        {
            scope.fail();
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.theme",
                               "Rejected theme preferences");
        }
    }

    theme.persist(
        [path, sinks](std::string_view bytes)
        {
            diagnostics::operation_measurement saving{sinks, {"editor.theme.save", "editor"}};
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            if (error || !write_editor_source(path, bytes, true))
            {
                diagnostics::write(sinks, diagnostics::log_level::warning, "editor.theme",
                                   "Could not save theme preferences");
                saving.fail();
                return false;
            }

            return true;
        });
}
} // namespace atlas::editor
