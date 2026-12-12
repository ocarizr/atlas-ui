/** @file @brief Name and locate a new project before publishing its destination. */
#include "project_commands.hpp"
#include "project_dialog_ids.h"
#include <Windows.h>
#include <algorithm>
#include <atlas/ui_content/palette.hpp>
#include <cwctype>
#include <dwmapi.h>
#include <shlobj.h>

namespace atlas::editor
{
namespace
{
/// @brief Convert a shared linear chrome swatch into the sRGB bytes expected by GDI.
COLORREF native_color(const ui::palette& palette, std::string_view key)
{
    const auto hex = ui_content::format_color(palette.color(palette.find(key)));
    const auto rgb = std::stoul(hex.substr(1, 6), nullptr, 16);
    return RGB((rgb >> 16) & 255U, (rgb >> 8) & 255U, rgb & 255U);
}

/// @brief Keep the form's selected path and palette alive for its entire modal lifetime.
struct dialog_state
{
    std::filesystem::path destination; ///< Accepted project folder.
    COLORREF face;                     ///< Panel background and labels.
    COLORREF field_fill;               ///< Editable field background.
    COLORREF accent;                   ///< Primary project action.
    COLORREF edge;                     ///< Button boundary.
    COLORREF text;                     ///< Shared foreground.
    bool custom;                       ///< Keep native colors in Windows high contrast.
};

/// @brief Read the complete edit control without truncating Unicode paths.
std::wstring field(HWND dialog, int id)
{
    const auto edit = GetDlgItem(dialog, id);
    std::wstring value(static_cast<std::size_t>(GetWindowTextLengthW(edit)) + 1, L'\0');
    value.resize(static_cast<std::size_t>(
        GetWindowTextW(edit, value.data(), static_cast<int>(value.size()))));
    return value;
}

/// @brief Accept one Windows folder component and reject reserved DOS device names.
bool valid_name(const std::wstring& value)
{
    if (value.empty() || value.size() > 255 || value.back() == L'.' || value.back() == L' ' ||
        value.find_first_of(L"<>:\"/\\|?*") != value.npos ||
        std::ranges::any_of(value,
                            [](wchar_t c)
                            {
                                return c < 32;
                            }))
    {
        return false;
    }

    auto stem = value.substr(0, value.find(L'.'));
    while (!stem.empty() && stem.back() == L' ')
    {
        stem.pop_back();
    }

    std::ranges::transform(stem, stem.begin(),
                           [](wchar_t c)
                           {
                               return static_cast<wchar_t>(std::towupper(c));
                           });
    if (stem == L"CON" || stem == L"NUL" || stem == L"AUX" || stem == L"PRN" || stem == L"CONIN$" ||
        stem == L"CONOUT$")
    {
        return false;
    }

    return !(stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) &&
             std::wstring_view{L"0123456789\u00b9\u00b2\u00b3"}.find(stem.back()) !=
                 std::wstring_view::npos);
}

/// @brief Keep preview, validation feedback and the default button in sync after each edit.
std::optional<std::filesystem::path> update_destination(HWND dialog)
{
    const auto name = field(dialog, ATLAS_PROJECT_NAME);
    const std::filesystem::path parent{field(dialog, ATLAS_PROJECT_LOCATION)};
    std::filesystem::path target;
    const wchar_t* status = L"";
    std::error_code error;
    if (!valid_name(name))
    {
        status = name.empty() ? L"Enter a project name." : L"Enter a valid folder name.";
    }
    else if (!parent.is_absolute() || !std::filesystem::is_directory(parent, error))
    {
        status = L"Choose an existing location.";
    }
    else
    {
        target = (parent / name).lexically_normal();
        if (std::filesystem::exists(target, error))
        {
            status = L"This folder already exists. Choose a different name or location.";
        }
        else if (error)
        {
            status = L"The destination could not be checked.";
        }
    }

    SetDlgItemTextW(dialog, ATLAS_PROJECT_DESTINATION, target.c_str());
    SetDlgItemTextW(dialog, ATLAS_PROJECT_STATUS, status);
    EnableWindow(GetDlgItem(dialog, IDOK), !*status);
    return *status ? std::nullopt : std::optional{target};
}

/// @brief Start the native folder picker at the currently entered location.
int CALLBACK initial_folder(HWND window, UINT message, LPARAM, LPARAM directory)
{
    if (message == BFFM_INITIALIZED)
    {
        SendMessageW(window, BFFM_SETSELECTIONW, TRUE, directory);
    }

    return 0;
}

/// @brief Browse only the parent directory. Cancellation keeps the current fields.
void browse(HWND dialog)
{
    const auto location = field(dialog, ATLAS_PROJECT_LOCATION);
    BROWSEINFOW options{};
    options.hwndOwner = dialog;
    options.lpszTitle = L"Choose the location for the new project";
    options.ulFlags = BIF_RETURNONLYFSDIRS;
    options.lpfn = initial_folder;
    options.lParam = reinterpret_cast<LPARAM>(location.c_str());
    const std::unique_ptr<std::remove_pointer_t<LPITEMIDLIST>, decltype(&CoTaskMemFree)> selection{
        SHBrowseForFolderW(&options), &CoTaskMemFree};
    wchar_t path[MAX_PATH]{};
    if (selection && SHGetPathFromIDListW(selection.get(), path))
    {
        SetDlgItemTextW(dialog, ATLAS_PROJECT_LOCATION, path);
    }
}

/// @brief Keep native button activation and focus while painting the editor's button colors.
void draw_button(const DRAWITEMSTRUCT& item, const dialog_state& state)
{
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool primary = item.CtlID == IDOK && !disabled;
    const auto dc = item.hDC;
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto fill = primary ? state.accent : state.field_fill;
    SetDCBrushColor(dc, state.custom ? fill : GetSysColor(COLOR_BTNFACE));
    FillRect(dc, &item.rcItem, brush);
    SetDCBrushColor(dc, state.custom ? state.edge : GetSysColor(COLOR_BTNTEXT));
    FrameRect(dc, &item.rcItem, brush);
    auto bounds = item.rcItem;
    if (item.itemState & ODS_SELECTED)
    {
        OffsetRect(&bounds, 1, 1);
    }

    wchar_t caption[64]{};
    GetWindowTextW(item.hwndItem, caption, 64);
    SetBkMode(dc, TRANSPARENT);
    const auto foreground = primary && GetRValue(fill) > 125 ? RGB(30, 25, 20) : state.text;
    SetTextColor(dc, disabled ? GetSysColor(COLOR_GRAYTEXT)
                              : (state.custom ? foreground : GetSysColor(COLOR_BTNTEXT)));
    DrawTextW(dc, caption, -1, &bounds,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE |
                  ((item.itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
    if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT))
    {
        InflateRect(&bounds, -3, -3);
        DrawFocusRect(dc, &bounds);
    }
}

/// @brief Consume commands within the modal loop and return only an explicitly accepted path.
INT_PTR CALLBACK project_dialog(HWND dialog, UINT message, WPARAM command, LPARAM parameter)
{
    try
    {
        if (message == WM_INITDIALOG)
        {
            SetWindowLongPtrW(dialog, DWLP_USER, parameter);
            const auto& state = *reinterpret_cast<dialog_state*>(parameter);
            if (state.custom)
            {
                const BOOL dark = GetRValue(state.face) < GetRValue(state.text);
                (void)DwmSetWindowAttribute(dialog, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                                            sizeof(dark));
            }

            wchar_t location[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(dialog, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT,
                                           location)))
            {
                SetDlgItemTextW(dialog, ATLAS_PROJECT_LOCATION, location);
            }

            (void)update_destination(dialog);
            return TRUE;
        }

        auto* state = reinterpret_cast<dialog_state*>(GetWindowLongPtrW(dialog, DWLP_USER));
        if (state && message == WM_DRAWITEM)
        {
            draw_button(*reinterpret_cast<const DRAWITEMSTRUCT*>(parameter), *state);
            return TRUE;
        }

        if (state && state->custom &&
            (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC ||
             message == WM_CTLCOLOREDIT))
        {
            const auto dc = reinterpret_cast<HDC>(command);
            const auto fill =
                message == WM_CTLCOLOREDIT ||
                        GetDlgCtrlID(reinterpret_cast<HWND>(parameter)) == ATLAS_PROJECT_DESTINATION
                    ? state->field_fill
                    : state->face;
            SetTextColor(dc, state->text);
            SetBkColor(dc, fill);
            SetDCBrushColor(dc, fill);
            return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
        }

        if (message != WM_COMMAND)
        {
            return FALSE;
        }

        const auto id = LOWORD(command);
        if ((id == ATLAS_PROJECT_NAME || id == ATLAS_PROJECT_LOCATION) &&
            HIWORD(command) == EN_CHANGE)
        {
            (void)update_destination(dialog);
        }
        else if (id == ATLAS_PROJECT_BROWSE)
        {
            browse(dialog);
        }
        else if (id == IDCANCEL)
        {
            EndDialog(dialog, IDCANCEL);
        }
        else if (id == IDOK)
        {
            if (auto target = update_destination(dialog))
            {
                state->destination = std::move(*target);
                EndDialog(dialog, IDOK);
            }
        }
        else
        {
            return FALSE;
        }

        return TRUE;
    }
    catch (...)
    {
        EndDialog(dialog, -1);
        return TRUE;
    }
}
} // namespace

/// @brief Open an accessible native form for project creation.
std::optional<std::filesystem::path> choose_new_project_directory(const ui::palette& palette)
{
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    const bool custom =
        SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        !(contrast.dwFlags & HCF_HIGHCONTRASTON);
    dialog_state result{{},
                        native_color(palette, "surface"),
                        native_color(palette, "control"),
                        native_color(palette, "accent"),
                        native_color(palette, "stone_edge"),
                        native_color(palette, "text"),
                        custom};
    const auto response =
        DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(ATLAS_NEW_PROJECT),
                        GetActiveWindow(), project_dialog, reinterpret_cast<LPARAM>(&result));
    if (response == -1)
    {
        throw std::runtime_error("Could not open the New Project dialog");
    }

    return response == IDOK ? std::optional{std::move(result.destination)} : std::nullopt;
}
} // namespace atlas::editor
