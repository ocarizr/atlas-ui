/** @file @brief Windows project folder validation and user-selected parent directories. */
#include "project_commands.hpp"
#include <Windows.h>
#include <algorithm>
#include <cwctype>
#include <shlobj.h>

namespace atlas::editor
{
namespace
{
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

/// @brief Start the native folder picker at the currently entered location.
int CALLBACK initial_folder(HWND window, UINT message, LPARAM, LPARAM directory)
{
    if (message == BFFM_INITIALIZED)
    {
        SendMessageW(window, BFFM_SETSELECTIONW, TRUE, directory);
    }

    return 0;
}

} // namespace

/// @brief Check whether a project name can be used as one Windows filename component.
bool valid_project_name(const std::filesystem::path& name)
{
    return valid_name(name.native());
}

/// @brief Validate a prospective project folder without publishing anything.
std::string project_destination_error(const std::filesystem::path& parent,
                                      const std::filesystem::path& name)
{
    std::string status;
    std::error_code error;
    if (!valid_project_name(name))
    {
        status = name.empty() ? "Enter a project name." : "Enter a valid folder name.";
    }
    else if (!parent.is_absolute() || !std::filesystem::is_directory(parent, error))
    {
        status = "Choose an existing location.";
    }
    else
    {
        const auto target = (parent / name).lexically_normal();
        if (std::filesystem::exists(target, error))
        {
            status = "This folder already exists. Choose a different name or location.";
        }
        else if (error)
        {
            status = "The destination could not be checked.";
        }
    }

    return status;
}

/// @brief Start new projects in the user's Documents directory.
std::filesystem::path default_project_location()
{
    wchar_t location[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, location)))
    {
        return location;
    }

    return {};
}

/// @brief Let the operating system choose only the parent folder.
std::optional<std::filesystem::path> browse_project_location(const std::filesystem::path& initial)
{
    BROWSEINFOW options{};
    options.hwndOwner = GetActiveWindow();
    options.lpszTitle = L"Choose a folder";
    options.ulFlags = BIF_RETURNONLYFSDIRS;
    options.lpfn = initial_folder;
    options.lParam = reinterpret_cast<LPARAM>(initial.c_str());
    const std::unique_ptr<std::remove_pointer_t<LPITEMIDLIST>, decltype(&CoTaskMemFree)> selection{
        SHBrowseForFolderW(&options), &CoTaskMemFree};
    wchar_t path[MAX_PATH]{};
    if (selection && SHGetPathFromIDListW(selection.get(), path))
    {
        return std::filesystem::path{path};
    }

    return {};
}

} // namespace atlas::editor
