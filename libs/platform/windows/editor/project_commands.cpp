/** @file @brief Publish a local project and launch independent editor windows on Windows. */
#include "project_commands.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "project_scaffold.hpp"
#include <Windows.h>
#include <chrono>
#include <commdlg.h>
#include <sstream>
#include <system_error>

namespace atlas::editor
{
namespace
{
/// @brief Git's parent repository overrides must never redirect a new project's index or objects.
std::vector<wchar_t> project_git_environment()
{
    const std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)> block{
        GetEnvironmentStringsW(), &FreeEnvironmentStringsW};
    if (!block)
    {
        return {};
    }

    std::vector<wchar_t> result;
    for (auto entry = block.get(); *entry != 0;)
    {
        const auto size = std::wcslen(entry) + 1;
        if (_wcsnicmp(entry, L"GIT_", 4) != 0)
        {
            result.insert(result.end(), entry, entry + size);
        }

        entry += size;
    }

    result.push_back(0);
    return result;
}

/// @brief Start an exact executable without command-shell interpretation.
bool launch(const std::filesystem::path& executable, const std::wstring& arguments,
            const std::filesystem::path& directory, bool wait)
{
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    auto command = L"\"" + executable.wstring() + L"\" " + arguments;
    auto environment = wait ? project_git_environment() : std::vector<wchar_t>{};
    if ((wait && environment.empty()) ||
        !CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        wait ? CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT : 0,
                        wait ? environment.data() : nullptr, directory.c_str(), &startup, &process))
    {
        return {};
    }

    CloseHandle(process.hThread);
    DWORD result = 0;
    if (wait)
    {
        if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 ||
            !GetExitCodeProcess(process.hProcess, &result))
        {
            result = 1;
        }
    }

    CloseHandle(process.hProcess);
    return result == 0;
}

/// @brief Read one bounded native environment value.
std::wstring environment_value(const wchar_t* name)
{
    const auto capacity = GetEnvironmentVariableW(name, nullptr, 0);
    if (capacity == 0 || capacity > 32768)
    {
        return {};
    }

    std::wstring value(capacity, L'\0');
    const auto size = GetEnvironmentVariableW(name, value.data(), capacity);
    value.resize(size < capacity ? size : 0);
    return value;
}

/// @brief Use only absolute PATH entries to resolve a native executable.
std::filesystem::path path_executable(const std::filesystem::path& relative)
{
    std::wistringstream entries{environment_value(L"PATH")};
    for (std::wstring entry; std::getline(entries, entry, L';');)
    {
        if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"')
        {
            entry = entry.substr(1, entry.size() - 2);
        }

        const auto candidate = std::filesystem::path{entry} / relative;
        std::error_code error;
        if (candidate.is_absolute() && std::filesystem::is_regular_file(candidate, error))
        {
            return candidate.lexically_normal();
        }
    }

    return {};
}

/// @brief Stage the supported engine gitlink offline. Checkout is an explicit author action.
bool initialize_git(const std::filesystem::path& directory)
{
    const auto git = path_executable(L"git.exe");
    if (git.empty())
    {
        return {};
    }

    return launch(git, L"init --object-format=sha1 --initial-branch=main", directory, true) &&
           launch(git,
                  L"add -- .gitmodules .gitattributes .gitignore README.md atlas.project.yaml "
                  L"atlas.catalog.xml "
                  L"project.code-workspace CMakeLists.txt CMakePresets.json src/main.cpp "
                  L"content/ui/startup.xml",
                  directory, true) &&
           launch(git,
                  L"update-index --add --cacheinfo 160000," +
                      std::wstring{project_scaffold::engine_revision} + L",vendor/atlas",
                  directory, true);
}

/// @brief Native text options for selecting an existing editor source.
struct source_picker
{
    const wchar_t* title;  ///< Caption displayed by the picker.
    const wchar_t* filter; ///< Null-separated Win32 filter list.
};

/// @brief Limit the picker to the requested kind of existing editor source.
std::optional<std::filesystem::path> select_source(source_picker options,
                                                   const std::filesystem::path& directory)
{
    std::wstring buffer(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrTitle = options.title;
    dialog.lpstrFilter = options.filter;
    dialog.lpstrInitialDir = directory.empty() ? nullptr : directory.c_str();
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_NOCHANGEDIR | OFN_DONTADDTORECENT | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
    if (GetOpenFileNameW(&dialog))
    {
        return std::filesystem::path{buffer.c_str()};
    }

    if (CommDlgExtendedError())
    {
        return std::filesystem::path{};
    }

    return {};
}

} // namespace

/// @brief Open the exact project and source paths through the Windows executable.
bool launch_project_code(std::span<const std::filesystem::path> paths)
{
    if (paths.empty())
    {
        return {};
    }

    const auto configured = environment_value(L"ATLAS_VSCODE_EXECUTABLE");
    auto executable = std::filesystem::path{configured};
    if (configured.empty())
    {
        executable = path_executable(L"Code.exe");
        if (executable.empty())
        {
            // VS Code normally adds its bin directory containing code.cmd to PATH.
            executable = path_executable(L"../Code.exe");
        }
    }

    std::error_code error;
    if (!executable.is_absolute() || !std::filesystem::is_regular_file(executable, error))
    {
        return {};
    }

    // Each path names a file, so neither quotation marks nor trailing separators are valid.
    std::wstring arguments = L"--reuse-window";
    for (const auto& path : paths)
    {
        arguments += L" \"" + path.native() + L"\"";
    }

    return launch(executable, arguments, paths.front().parent_path(), false);
}

/// @brief Open only an existing Atlas project descriptor.
std::optional<std::filesystem::path> choose_project_descriptor()
{
    return select_source(
        {.title = L"Open Atlas Project", .filter = L"Atlas project\0atlas.project.yaml\0"}, {});
}

/// @brief Open an authored widget XML source.
std::optional<std::filesystem::path> choose_widget_document(const std::filesystem::path& directory)
{
    return select_source({.title = L"Open Widget Document", .filter = L"Widget documents\0*.xml\0"},
                         directory);
}

/// @brief Choose an existing Windows icon from the system file picker.
std::optional<std::filesystem::path> choose_project_icon()
{
    return select_source({.title = L"Choose executable icon", .filter = L"Windows icon\0*.ico\0"},
                         {});
}

namespace
{
/// @brief Install project metadata and a launchable startup source before Git admission.
bool write_project_sources(const std::filesystem::path& stage, assets::asset_id startup_id)
{
    if (!write_editor_source(stage / "src" / "main.cpp",
                             "#include \"renderer_host.hpp\"\n\n"
                             "int main(int argc, char** argv)\n{\n"
                             "    return atlas::application::run_renderer_host(\n"
                             "        atlas::application::application_kind::game, argc, argv,\n"
                             "        \"" +
                                 assets::format_id(startup_id) + "\");\n}\n"))
    {
        return false;
    }

    if (!write_editor_source(stage / "CMakeLists.txt", project_scaffold::cmake))
    {
        return false;
    }

    if (!write_editor_source(stage / "CMakePresets.json", project_scaffold::presets))
    {
        return false;
    }

    if (!write_editor_source(stage / "project.code-workspace",
                             "{\"folders\":[{\"path\":\".\"}]}\n"))
    {
        return false;
    }

    if (!write_editor_source(
            stage / ".gitignore",
            "/.atlas/\n/build/\n/dist/\n*.atlas-recovery.xml\n*.atlas-flow-recovery.xml\n"))
    {
        return false;
    }

    if (!write_editor_source(stage / ".gitattributes", "* text=auto\n/content/** -text\n"))
    {
        return false;
    }

    if (!write_editor_source(stage / ".gitmodules",
                             "[submodule \"vendor/atlas\"]\n\tpath = vendor/atlas\n\turl = "
                             "https://github.com/ocarizr/atlas-ui.git\n"))
    {
        return false;
    }

    if (!write_editor_source(stage / "README.md", project_scaffold::readme))
    {
        return false;
    }

    return true;
}

/// @brief Populate a private folder so incomplete writes are never exposed as a project.
bool scaffold_project(const std::filesystem::path& stage, jobs::job_system& jobs,
                      const diagnostics::services& sinks)
{
    const auto descriptor = stage / "atlas.project.yaml";
    if (!write_editor_source(descriptor, "version: 1\nengine: vendor/atlas\n"))
    {
        return false;
    }

    const auto project = application::load_project_descriptor(descriptor);
    if (!project)
    {
        return false;
    }

    const auto repository = open_asset_repository(*project, jobs, sinks);
    const auto* ui = project->source_root("ui");
    const auto path = project->catalog();
    const auto* addons = project->area("add_ons");
    const auto* tests = project->area("tests");
    const auto* engine = project->area("engine");
    if (!repository || !ui || !path || !addons || !tests || !engine)
    {
        return false;
    }

    auto catalog = repository->snapshot().document();
    const auto allocated = assets::try_allocate_id(catalog);
    if (!allocated.has_value() ||
        !write_editor_source(*ui / "startup.xml", project_scaffold::startup))
    {
        return false;
    }

    const auto startup_id = *allocated.value_if();
    catalog.records.push_back({.reference = {startup_id, assets::asset_type::ui},
                               .source = {"ui", "startup.xml"},
                               .byte_size = project_scaffold::startup.size()});
    const auto snapshot = assets::try_compile(std::move(catalog), sinks);
    if (!snapshot.has_value())
    {
        return false;
    }

    const auto xml = assets::try_write_xml(*snapshot.value_if(), sinks);
    if (!xml.has_value() || !write_editor_source(*path, *xml.value_if()))
    {
        return false;
    }

    std::error_code ec;
    for (const auto& directory : {*addons, *tests / "lua", *engine, stage / "src"})
    {
        std::filesystem::create_directories(directory, ec);
        if (ec)
        {
            return false;
        }
    }

    if (!write_project_sources(stage, startup_id))
    {
        return false;
    }

    return initialize_git(stage);
}
} // namespace

/// @brief Build beside the chosen destination, then publish once without replacing any folder.
std::optional<std::filesystem::path> create_editor_project(const std::filesystem::path& target,
                                                           jobs::job_system& jobs,
                                                           const diagnostics::services& sinks)
{

    std::error_code ec;
    if (target.empty() || std::filesystem::exists(target, ec) || ec)
    {
        return {};
    }

    const auto stage =
        target.parent_path() /
        (L".atlas-new-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!std::filesystem::create_directory(stage, ec))
    {
        return {};
    }

    if (!scaffold_project(stage, jobs, sinks) || !MoveFileW(stage.c_str(), target.c_str()))
    {
        std::filesystem::remove_all(stage, ec);
        return {};
    }

    return target / "atlas.project.yaml";
}

/// @brief Start an independent editor with the selected project.
bool open_project_window(const std::filesystem::path& descriptor, bool warp)
{
    if (descriptor.filename() != "atlas.project.yaml")
    {
        return {};
    }

    if (!application::load_project_descriptor(descriptor) || installed_tools_root().empty())
    {
        return false;
    }

    const auto executable = installed_tools_root().parent_path().parent_path() / "atlas_editor.exe";
    return launch(executable,
                  warp ? L"--project atlas.project.yaml --workspace-shell --warp"
                       : L"--project atlas.project.yaml --workspace-shell",
                  descriptor.parent_path(), false);
}
} // namespace atlas::editor
