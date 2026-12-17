/** @file @brief Publish a local project and launch independent editor windows on Windows. */
#include "project_commands.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "project_scaffold.hpp"
#include <Windows.h>
#include <commdlg.h>
#include <random>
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
        throw std::runtime_error("Could not read the environment for project creation");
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
void launch(const std::filesystem::path& executable, const std::wstring& arguments,
            const std::filesystem::path& directory, bool wait)
{
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    auto command = L"\"" + executable.wstring() + L"\" " + arguments;
    auto environment = wait ? project_git_environment() : std::vector<wchar_t>{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        wait ? CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT : 0,
                        wait ? environment.data() : nullptr, directory.c_str(), &startup, &process))
    {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                "Start project tool");
    }

    CloseHandle(process.hThread);
    DWORD result = 0;
    if (wait)
    {
        WaitForSingleObject(process.hProcess, INFINITE);
        if (!GetExitCodeProcess(process.hProcess, &result))
        {
            result = 1;
        }
    }

    CloseHandle(process.hProcess);
    if (result != 0)
    {
        throw std::runtime_error("Git could not initialize the new project");
    }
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
void initialize_git(const std::filesystem::path& directory)
{
    const auto git = path_executable(L"git.exe");
    if (git.empty())
    {
        throw std::runtime_error("Install Git for Windows and add it to PATH to create a project");
    }

    launch(git, L"init --object-format=sha1 --initial-branch=main", directory, true);
    launch(git,
           L"add -- .gitmodules .gitattributes .gitignore README.md atlas.project.yaml "
           L"atlas.catalog.xml "
           L"project.code-workspace CMakeLists.txt CMakePresets.json src/main.cpp "
           L"content/ui/startup.xml",
           directory, true);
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
        throw std::runtime_error("Project selection failed");
    }

    return {};
}

} // namespace

/// @brief Open the exact project and source paths through the Windows executable.
void launch_project_code(std::span<const std::filesystem::path> paths)
{
    if (paths.empty())
    {
        throw std::invalid_argument("A project workspace path is required");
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
        throw std::invalid_argument(
            "Configure VS Code by setting ATLAS_VSCODE_EXECUTABLE to Code.exe and retry");
    }

    // Each path names a file, so neither quotation marks nor trailing separators are valid.
    std::wstring arguments = L"--reuse-window";
    for (const auto& path : paths)
    {
        arguments += L" \"" + path.native() + L"\"";
    }

    launch(executable, arguments, paths.front().parent_path(), false);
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

/// @brief Build beside the chosen destination, then publish once without replacing any folder.
std::filesystem::path create_editor_project(const std::filesystem::path& target,
                                            jobs::job_system& jobs,
                                            const diagnostics::services& sinks)
{
    if (std::filesystem::exists(target))
    {
        throw std::runtime_error(
            "Choose a new project folder name; the destination already exists");
    }

    const auto stage =
        target.parent_path() / (L".atlas-new-" + std::to_wstring(std::random_device{}()));
    if (!std::filesystem::create_directory(stage))
    {
        throw std::runtime_error("Could not reserve a temporary project directory");
    }

    try
    {
        const auto descriptor = stage / "atlas.project.yaml";
        write_editor_source(descriptor, "version: 1\nengine: vendor/atlas\n");
        const auto project = application::load_project_descriptor(descriptor);
        auto catalog = open_asset_repository(project, jobs, sinks)->snapshot().document();
        const auto startup_id = assets::allocate_id(catalog);
        write_editor_source(project.source_root("ui") / "startup.xml", project_scaffold::startup);
        catalog.records.push_back({.reference = {startup_id, assets::asset_type::ui},
                                   .source = {"ui", "startup.xml"},
                                   .byte_size = project_scaffold::startup.size()});
        write_editor_source(
            project.catalog(),
            assets::write_xml(assets::catalog::compile(std::move(catalog), sinks), sinks));
        std::filesystem::create_directories(project.area("add_ons"));
        std::filesystem::create_directories(project.area("tests") / "lua");
        std::filesystem::create_directories(project.area("engine"));
        std::filesystem::create_directory(stage / "src");
        write_editor_source(stage / "src" / "main.cpp",
                            "#include \"renderer_host.hpp\"\n\n"
                            "int main(int argc, char** argv)\n{\n"
                            "    return atlas::application::run_renderer_host(\n"
                            "        atlas::application::application_kind::game, argc, argv,\n"
                            "        \"" +
                                assets::format_id(startup_id) + "\");\n}\n");
        write_editor_source(stage / "CMakeLists.txt", project_scaffold::cmake);
        write_editor_source(stage / "CMakePresets.json", project_scaffold::presets);
        write_editor_source(stage / "project.code-workspace", "{\"folders\":[{\"path\":\".\"}]}\n");
        write_editor_source(
            stage / ".gitignore",
            "/.atlas/\n/build/\n/dist/\n*.atlas-recovery.xml\n*.atlas-flow-recovery.xml\n");
        write_editor_source(stage / ".gitattributes", "* text=auto\n/content/** -text\n");
        write_editor_source(stage / ".gitmodules",
                            "[submodule \"vendor/atlas\"]\n\tpath = vendor/atlas\n\turl = "
                            "https://github.com/ocarizr/atlas-ui.git\n");
        write_editor_source(stage / "README.md", project_scaffold::readme);
        initialize_git(stage);
        if (!MoveFileW(stage.c_str(), target.c_str()))
        {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "Publish new project folder");
        }
    }
    catch (...)
    {
        std::filesystem::remove_all(stage);
        throw;
    }

    return target / "atlas.project.yaml";
}

/// @brief Keep the current project and its unsaved editors alive in their original window.
void open_project_window(const std::filesystem::path& descriptor, bool warp)
{
    if (descriptor.filename() != "atlas.project.yaml")
    {
        throw std::invalid_argument("Select the project's atlas.project.yaml descriptor");
    }

    (void)application::load_project_descriptor(descriptor);
    const auto executable = installed_tools_root().parent_path().parent_path() / "atlas_editor.exe";
    launch(executable,
           warp ? L"--project atlas.project.yaml --workspace-shell --warp"
                : L"--project atlas.project.yaml --workspace-shell",
           descriptor.parent_path(), false);
}
} // namespace atlas::editor
