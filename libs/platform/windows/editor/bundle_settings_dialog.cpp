/** @file @brief Project encryption settings and masked Windows credential provisioning. */
#include "bundle_settings_resource.h"
#include "document_file.hpp"
#include "project_commands.hpp"
#include <Windows.h>
#include <atlas/application/bundle_settings.hpp>
#include <stdexcept>

namespace atlas::editor
{
namespace
{
/// @brief Portable suite values in combo box order.
constexpr std::array suites{asset_crypto::suite::none, asset_crypto::suite::aes_256_gcm,
                            asset_crypto::suite::aes_128_gcm,
                            asset_crypto::suite::chacha20_poly1305};
/// @brief Display labels in the same order as the portable suite values.
constexpr std::array labels{L"Disabled", L"AES-256-GCM", L"AES-128-GCM", L"ChaCha20-Poly1305"};

/// @brief Settings snapshot and project context for one modal interaction.
struct dialog_state
{
    /// @brief Authorized project layout for settings publication.
    const application::project_descriptor& project;
    /// @brief Catalog namespace used for credential lookup.
    assets::namespace_id space;
    /// @brief Initial public policy as loaded from the project.
    application::bundle_settings settings;
};

/// @brief Display UTF-8 diagnostics through native Unicode controls.
void set_text(HWND dialog, int field, std::string_view value)
{
    const auto size =
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (size)
    {
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), wide.data(),
                            size);
    }

    SetDlgItemTextW(dialog, field, wide.c_str());
}

/// @brief Read one bounded non-secret policy field.
std::optional<std::string> read_ascii(HWND dialog, int field)
{
    std::array<wchar_t, 1025> value{};
    const auto length =
        GetDlgItemTextW(dialog, field, value.data(), static_cast<int>(value.size()));
    std::string text;
    for (const auto symbol : std::span(value).first(length))
    {
        if (symbol > 127)
        {
            return {};
        }

        text.push_back(static_cast<char>(symbol));
    }

    return text;
}

/// @brief Populate the form and constrain editable lengths.
void initialize(HWND dialog, const dialog_state& state)
{
    for (std::size_t index = 0; index < labels.size(); ++index)
    {
        SendDlgItemMessageW(dialog, ATLAS_BUNDLE_SUITE, CB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(labels[index]));
        if (state.settings.algorithm == suites[index])
        {
            SendDlgItemMessageW(dialog, ATLAS_BUNDLE_SUITE, CB_SETCURSEL, index, 0);
        }
    }

    SendDlgItemMessageW(dialog, ATLAS_BUNDLE_DEFAULT_KEY, EM_SETLIMITTEXT, 10, 0);
    SendDlgItemMessageW(dialog, ATLAS_BUNDLE_TYPE_KEYS, EM_SETLIMITTEXT, 1024, 0);
    SendDlgItemMessageW(dialog, ATLAS_BUNDLE_PROVISION_ID, EM_SETLIMITTEXT, 10, 0);
    SendDlgItemMessageW(dialog, ATLAS_BUNDLE_PROVISION_VALUE, EM_SETLIMITTEXT, 65, 0);
    if (state.settings.default_key)
    {
        set_text(dialog, ATLAS_BUNDLE_DEFAULT_KEY, std::to_string(state.settings.default_key));
    }

    std::string overrides;
    for (const auto& [type, id] : state.settings.type_keys)
    {
        overrides += assets::format_type(type);
        overrides += '=' + std::to_string(id) + "\r\n";
    }

    set_text(dialog, ATLAS_BUNDLE_TYPE_KEYS, overrides);
}

/// @brief Read the staged public policy and validate override syntax.
std::optional<application::bundle_settings> read_settings(HWND dialog)
{
    const auto selected = SendDlgItemMessageW(dialog, ATLAS_BUNDLE_SUITE, CB_GETCURSEL, 0, 0);
    if (selected < 0 || static_cast<std::size_t>(selected) >= suites.size())
    {
        return {};
    }

    application::bundle_settings result{suites.at(static_cast<std::size_t>(selected))};
    if (result.algorithm == asset_crypto::suite::none)
    {
        return result;
    }

    const auto key = read_ascii(dialog, ATLAS_BUNDLE_DEFAULT_KEY);
    const auto text = read_ascii(dialog, ATLAS_BUNDLE_TYPE_KEYS);
    if (!key || !text)
    {
        return {};
    }

    const auto default_key = application::parse_key_id(*key);
    if (!default_key)
    {
        return {};
    }

    result.default_key = *default_key;
    std::string_view lines{*text};
    while (!lines.empty())
    {
        const auto line_end = lines.find('\n');
        auto line = lines.substr(0, line_end);
        lines =
            line_end == std::string_view::npos ? std::string_view{} : lines.substr(line_end + 1);
        if (line.ends_with('\r'))
        {
            line.remove_suffix(1);
        }

        if (line.empty())
        {
            continue;
        }

        const auto delimiter = line.find('=');
        if (delimiter == std::string_view::npos)
        {
            return {};
        }

        const auto type = assets::try_parse_type(line.substr(0, delimiter));
        const auto id = application::parse_key_id(line.substr(delimiter + 1));
        if (!type.has_value() || !id || !result.type_keys.emplace(*type.value_if(), *id).second)
        {
            return {};
        }
    }

    return result;
}

/// @brief Transfer a masked credential directly to the Windows vault.
void provision(HWND dialog, assets::namespace_id space)
{
    /// @brief Keep temporary credential text out of general string storage.
    struct masked_input
    {
        /// @brief Bounded native edit-control buffer.
        std::array<wchar_t, 66> text{};
        /// @brief ASCII credential buffer for decoding.
        std::array<char, 64> hex{};

        /// @brief Erase both copies on successful and failed provisioning.
        ~masked_input()
        {
            SecureZeroMemory(text.data(), sizeof(text));
            SecureZeroMemory(hex.data(), sizeof(hex));
        }
    } input;

    const auto count = GetDlgItemTextW(dialog, ATLAS_BUNDLE_PROVISION_VALUE, input.text.data(),
                                       static_cast<int>(input.text.size()));
    SetDlgItemTextW(dialog, ATLAS_BUNDLE_PROVISION_VALUE, L"");
    if (count != input.hex.size())
    {
        set_text(dialog, ATLAS_BUNDLE_STATUS, "A bundle credential requires 64 hexadecimal digits");
        return;
    }

    for (std::size_t index = 0; index < input.hex.size(); ++index)
    {
        if (input.text[index] > 127)
        {
            set_text(dialog, ATLAS_BUNDLE_STATUS,
                     "A bundle credential requires 64 hexadecimal digits");
            return;
        }

        input.hex[index] = static_cast<char>(input.text[index]);
    }

    asset_crypto::secret key;
    const auto version = read_ascii(dialog, ATLAS_BUNDLE_PROVISION_ID);
    const auto id = version ? application::parse_key_id(*version) : std::nullopt;
    if (!id || !application::decode_bundle_key({input.hex.data(), input.hex.size()}, key) ||
        !application::provision_bundle_key(space, *id, key))
    {
        set_text(dialog, ATLAS_BUNDLE_STATUS,
                 "Cannot store key. Check the key version and hexadecimal value.");
        return;
    }

    set_text(dialog, ATLAS_BUNDLE_STATUS, "Key stored for the current Windows user.");
}

/// @brief Route dialog messages without throwing through the Windows callback.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters) -- The Windows ABI fixes the argument order.
INT_PTR CALLBACK dialog_proc(HWND dialog, UINT message, WPARAM command, LPARAM data)
{
    if (message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(dialog, DWLP_USER, data);
        // NOLINTNEXTLINE(performance-no-int-to-ptr) -- Win32 LPARAM carries the pointer.
        initialize(dialog, *reinterpret_cast<const dialog_state*>(data));
        return TRUE;
    }

    if (message != WM_COMMAND)
    {
        return FALSE;
    }

    const auto* state =
        // NOLINTNEXTLINE(performance-no-int-to-ptr) -- Win32 stores pointers as LONG_PTR.
        reinterpret_cast<const dialog_state*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (!state)
    {
        return FALSE;
    }

    switch (LOWORD(command))
    {
        case IDOK:
        {
            const auto path = application::bundle_settings_path(state->project);
            const auto settings = read_settings(dialog);
            const auto serialized =
                settings ? application::write_bundle_settings(*settings) : std::nullopt;
            if (!path || !serialized || !write_editor_source(*path, *serialized))
            {
                set_text(dialog, ATLAS_BUNDLE_STATUS,
                         "Cannot save settings. Use valid asset types and unique key assignments.");
                return TRUE;
            }

            EndDialog(dialog, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        case ATLAS_BUNDLE_PROVISION:
            if (HIWORD(command) == BN_CLICKED)
            {
                provision(dialog, state->space);
            }
            return TRUE;
        default:
            return FALSE;
    }
}
} // namespace

/// @brief Open the modal editor for the selected project's encryption settings.
bool edit_project_bundle_settings(const application::project_descriptor& project,
                                  assets::namespace_id space)
{
    const auto loaded = application::load_bundle_settings(project);
    if (!loaded)
    {
        return false;
    }

    const dialog_state state{project, space, *loaded};
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(ATLAS_BUNDLE_SETTINGS_DIALOG),
                        GetActiveWindow(), &dialog_proc, reinterpret_cast<LPARAM>(&state)) == -1)
    {
        return false;
    }

    return true;
}
} // namespace atlas::editor
