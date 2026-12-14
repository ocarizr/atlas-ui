/** @file @brief Modal project settings and responsive package export feedback. */
#include "project_commands.hpp"
#include "project_package.hpp"
#include "project_settings_resource.h"
#include <Windows.h>
#include <atlas/ui_content/palette.hpp>
#include <future>

namespace atlas::editor
{
namespace
{
constexpr std::array profiles{"debug", "test", "shipping"}; ///< Profile selector order.
constexpr UINT_PTR export_timer = 1;                        ///< Modal owner polling for one export.

struct dialog_state
{
    const application::project_descriptor& project;   ///< Active project.
    const assets::catalog_document& catalog;          ///< Saved Flow choices.
    const std::function<void()>& save_sources;        ///< Flush authored work before starting.
    const std::function<std::string()>& compile_flow; ///< Capture the active authoring graph.
    const ui::palette& palette;                   ///< Stable project colors selected by the owner.
    project_package_settings settings;            ///< Draft loaded from the project sidecar.
    std::vector<assets::asset_id> flows{{}};      ///< First option leaves the graph unspecified.
    std::future<std::filesystem::path> pending{}; ///< Join export before releasing the dialog.
};

std::wstring wide(std::string_view value)
{
    return std::filesystem::path{std::u8string(value.begin(), value.end())}.wstring();
}

std::filesystem::path field(HWND dialog, int id)
{
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(GetDlgItem(dialog, id))) + 1,
                      L'\0');
    text.resize(GetDlgItemTextW(dialog, id, text.data(), static_cast<int>(text.size())));
    return std::filesystem::path{text};
}

std::string utf8(const std::filesystem::path& value)
{
    const auto text = value.u8string();
    return {text.begin(), text.end()};
}

void add_choice(HWND dialog, int id, const wchar_t* label)
{
    SendDlgItemMessageW(dialog, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
}

void select_choice(HWND dialog, int id, std::size_t index)
{
    SendDlgItemMessageW(dialog, id, CB_SETCURSEL, index, 0);
}

std::size_t selected(HWND dialog, int id)
{
    return static_cast<std::size_t>(SendDlgItemMessageW(dialog, id, CB_GETCURSEL, 0, 0));
}

void initialize(HWND dialog, dialog_state& state)
{
    const auto& settings = state.settings;
    SetDlgItemTextW(dialog, ATLAS_PROJECT_NAME, wide(settings.launch.name).c_str());
    SetDlgItemTextW(dialog, ATLAS_PROJECT_VERSION, wide(settings.launch.version).c_str());
    SetDlgItemTextW(dialog, ATLAS_PROJECT_DESTINATION, settings.destination.c_str());
    SetDlgItemTextW(dialog, ATLAS_PROJECT_RUNTIME, settings.runtime.c_str());
    SetDlgItemTextW(dialog, ATLAS_PROJECT_ICON, settings.icon.c_str());
    add_choice(dialog, ATLAS_PROJECT_PROFILE, L"Debug");
    add_choice(dialog, ATLAS_PROJECT_PROFILE, L"Test");
    add_choice(dialog, ATLAS_PROJECT_PROFILE, L"Shipping");
    for (std::size_t index = 0; index < profiles.size(); ++index)
    {
        if (settings.profile == profiles[index])
        {
            select_choice(dialog, ATLAS_PROJECT_PROFILE, index);
        }
    }

    add_choice(dialog, ATLAS_PROJECT_FLOW,
               state.compile_flow ? L"Current Flow Manager graph" : L"Select a saved Flow");
    std::size_t choice = 0;
    for (const auto& record : state.catalog.records)
    {
        if (record.reference.type == assets::asset_type::flow)
        {
            if (record.reference.id == settings.launch.flow)
            {
                choice = state.flows.size();
            }

            state.flows.push_back(record.reference.id);
            add_choice(dialog, ATLAS_PROJECT_FLOW, wide(record.source.path).c_str());
        }
    }

    select_choice(
        dialog, ATLAS_PROJECT_FLOW,
        !state.compile_flow && !settings.launch.flow.local && state.flows.size() == 2 ? 1 : choice);
}

void busy(HWND dialog, bool exporting)
{
    for (const int id :
         {ATLAS_PROJECT_NAME, ATLAS_PROJECT_VERSION, ATLAS_PROJECT_PROFILE, ATLAS_PROJECT_FLOW,
          ATLAS_PROJECT_DESTINATION, ATLAS_PROJECT_RUNTIME, ATLAS_PROJECT_ICON,
          ATLAS_PROJECT_BROWSE_DESTINATION, ATLAS_PROJECT_BROWSE_RUNTIME, ATLAS_PROJECT_BROWSE_ICON,
          ATLAS_PROJECT_ENCRYPTION, ATLAS_PROJECT_EXPORT, IDOK, IDCANCEL})
    {
        EnableWindow(GetDlgItem(dialog, id), !exporting);
    }
}

void submit(HWND dialog, dialog_state& state, bool exporting)
{
    auto& settings = state.settings;
    settings.launch.name = utf8(field(dialog, ATLAS_PROJECT_NAME));
    settings.launch.version = utf8(field(dialog, ATLAS_PROJECT_VERSION));
    settings.launch.flow = state.flows.at(selected(dialog, ATLAS_PROJECT_FLOW));
    settings.profile = profiles.at(selected(dialog, ATLAS_PROJECT_PROFILE));
    settings.destination = field(dialog, ATLAS_PROJECT_DESTINATION);
    settings.runtime = field(dialog, ATLAS_PROJECT_RUNTIME);
    settings.icon = field(dialog, ATLAS_PROJECT_ICON);
    save_project_package_settings(state.project, settings);
    if (!exporting)
    {
        SetDlgItemTextW(dialog, ATLAS_PROJECT_STATUS, L"Project settings saved.");
        return;
    }

    state.save_sources();
    project_package_sources sources{
        !settings.launch.flow.local && state.compile_flow ? state.compile_flow() : "",
        ui_content::write_palette_xml(state.palette)};
    if (!SetTimer(dialog, export_timer, 50, nullptr))
    {
        throw std::runtime_error("Cannot monitor package export");
    }

    try
    {
        state.pending = std::async(std::launch::async,
                                   [project = state.project, settings, sources = std::move(sources)]
                                   {
                                       return export_project_package(project, settings, sources);
                                   });
    }
    catch (...)
    {
        KillTimer(dialog, export_timer);
        throw;
    }

    busy(dialog, true);
    SetDlgItemTextW(dialog, ATLAS_PROJECT_STATUS, L"Cooking content and assembling the package...");
}

INT_PTR CALLBACK settings_proc(HWND dialog, UINT message, WPARAM command, LPARAM data)
{
    try
    {
        if (message == WM_INITDIALOG)
        {
            SetWindowLongPtrW(dialog, DWLP_USER, data);
            initialize(dialog, *reinterpret_cast<dialog_state*>(data));
            return TRUE;
        }

        auto* state = reinterpret_cast<dialog_state*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (!state)
        {
            return FALSE;
        }

        if (state->pending.valid())
        {
            if (message == WM_TIMER && command == export_timer &&
                state->pending.wait_for(std::chrono::seconds{0}) == std::future_status::ready)
            {
                KillTimer(dialog, export_timer);
                busy(dialog, false);
                const auto completed = L"Package created in " + state->pending.get().wstring();
                SetDlgItemTextW(dialog, ATLAS_PROJECT_STATUS, completed.c_str());
            }

            return message == WM_TIMER || message == WM_CLOSE || message == WM_COMMAND;
        }

        if (message != WM_COMMAND)
        {
            return FALSE;
        }

        switch (LOWORD(command))
        {
            case IDCANCEL:
                EndDialog(dialog, IDCANCEL);
                return TRUE;
            case IDOK:
            case ATLAS_PROJECT_EXPORT:
                submit(dialog, *state, LOWORD(command) == ATLAS_PROJECT_EXPORT);
                return TRUE;
            case ATLAS_PROJECT_ENCRYPTION:
                edit_project_bundle_settings(state->project, state->catalog.space);
                return TRUE;
            case ATLAS_PROJECT_BROWSE_DESTINATION:
            case ATLAS_PROJECT_BROWSE_RUNTIME:
            {
                const auto control = LOWORD(command) == ATLAS_PROJECT_BROWSE_RUNTIME
                                         ? ATLAS_PROJECT_RUNTIME
                                         : ATLAS_PROJECT_DESTINATION;
                if (const auto path = browse_project_location(field(dialog, control)))
                {
                    SetDlgItemTextW(dialog, control, path->c_str());
                }
                return TRUE;
            }
            case ATLAS_PROJECT_BROWSE_ICON:
                if (const auto path = choose_project_icon())
                {
                    SetDlgItemTextW(dialog, ATLAS_PROJECT_ICON, path->c_str());
                }
                return TRUE;
            default:
                return FALSE;
        }
    }
    catch (const std::exception& error)
    {
        SetDlgItemTextW(dialog, ATLAS_PROJECT_STATUS, wide(error.what()).c_str());
        return TRUE;
    }
}
} // namespace

void edit_project_settings(const application::project_descriptor& project,
                           const assets::catalog_document& catalog,
                           const std::function<void()>& save_sources,
                           const std::function<std::string()>& compile_flow,
                           const ui::palette& palette)
{
    dialog_state state{project,      catalog, save_sources,
                       compile_flow, palette, load_project_package_settings(project)};
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(ATLAS_PROJECT_SETTINGS),
                        GetActiveWindow(), &settings_proc, reinterpret_cast<LPARAM>(&state)) == -1)
    {
        throw std::runtime_error("Cannot open project settings");
    }
}
} // namespace atlas::editor
