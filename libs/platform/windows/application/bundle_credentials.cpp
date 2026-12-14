/** @file @brief Windows vault and explicitly provisioned process credentials. */
#include <Windows.h>
#include <atlas/application/bundle_settings.hpp>
#include <cstring>
#include <wincred.h>

namespace atlas::application
{
namespace
{
/// @brief Build a project-scoped credential suffix shared by both sources.
std::string credential_name(assets::namespace_id space, asset_crypto::key_id id)
{
    return assets::format_namespace(space) + "_" + std::to_string(id);
}

/// @brief Build the generic Windows Credential Manager target name.
std::wstring vault_name(std::string_view name)
{
    return L"Atlas.Bundle." + std::wstring(name.begin(), name.end());
}

/// @brief Bound external credential text to the exact accepted representation.
struct credential_buffer
{
    /// @brief Erase the operating-system environment buffer on every exit.
    ~credential_buffer()
    {
        SecureZeroMemory(bytes.data(), bytes.size());
    }

    /// @brief Storage for 64 digits and a terminator.
    std::array<char, 65> bytes{};
};

/// @brief Clear the secret blob before returning the allocation to Windows.
void release_credential(CREDENTIALW* credential)
{
    if (credential)
    {
        if (credential->CredentialBlob)
        {
            SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
        }

        CredFree(credential);
    }
}

/// @brief Resolve an explicitly supplied environment credential or the user's vault.
std::shared_ptr<const asset_crypto::secret> read_key(const std::string& name)
{
    const auto variable = "ATLAS_BUNDLE_KEY_" + name;
    credential_buffer input;
    SetLastError(ERROR_SUCCESS);
    const auto length = GetEnvironmentVariableA(variable.c_str(), input.bytes.data(),
                                                static_cast<DWORD>(input.bytes.size()));
    if (length || GetLastError() != ERROR_ENVVAR_NOT_FOUND)
    {
        if (length != input.bytes.size() - 1)
        {
            throw std::invalid_argument("Invalid externally provisioned bundle credential length");
        }

        auto key = std::make_shared<asset_crypto::secret>();
        decode_bundle_key({input.bytes.data(), length}, *key);
        return key;
    }

    PCREDENTIALW raw{};
    if (!CredReadW(vault_name(name).c_str(), CRED_TYPE_GENERIC, 0, &raw))
    {
        if (GetLastError() == ERROR_NOT_FOUND)
        {
            return {};
        }

        throw std::runtime_error("Cannot access the Windows bundle credential");
    }

    const std::unique_ptr<CREDENTIALW, decltype(&release_credential)> credential{
        raw, &release_credential};
    auto key = std::make_shared<asset_crypto::secret>();
    if (credential->CredentialBlobSize != key->bytes.size())
    {
        throw std::invalid_argument("Invalid Windows bundle credential length");
    }

    std::memcpy(key->bytes.data(), credential->CredentialBlob, key->bytes.size());
    return key;
}
} // namespace

/// @brief Bind the credential lookup to one trusted project namespace.
asset_crypto::key_provider project_bundle_keys(assets::namespace_id space)
{
    return [space](asset_crypto::key_id id)
    {
        return read_key(credential_name(space, id));
    };
}

/// @brief Persist a new immutable credential version without replacing an old version.
void provision_bundle_key(assets::namespace_id space, asset_crypto::key_id id,
                          const asset_crypto::secret& key)
{
    if (!id)
    {
        throw std::invalid_argument("Invalid bundle credential ID");
    }

    auto name = vault_name(credential_name(space, id));
    // Cross-process writers serialize the read-before-create transaction.
    const auto guard_name = L"Local\\Atlas.Bundle.Provision." + name;
    const auto mutex = CreateMutexW(nullptr, FALSE, guard_name.c_str());
    if (!mutex)
    {
        throw std::runtime_error("Cannot reserve the Windows bundle credential");
    }

    const std::unique_ptr<void, decltype(&CloseHandle)> guard{mutex, &CloseHandle};
    const auto acquired = WaitForSingleObject(mutex, 5000);
    if (acquired != WAIT_OBJECT_0 && acquired != WAIT_ABANDONED)
    {
        throw std::runtime_error("Cannot reserve the Windows bundle credential");
    }

    /// @brief Release the acquired cross-process write reservation on every exit.
    struct mutex_owner
    {
        /// @brief Handle retained by the enclosing guard until the lock is released.
        HANDLE handle;

        /// @brief Unlock before the outer guard closes the handle.
        ~mutex_owner()
        {
            ReleaseMutex(handle);
        }
    } lock{mutex};

    PCREDENTIALW existing{};
    if (CredReadW(name.c_str(), CRED_TYPE_GENERIC, 0, &existing))
    {
        release_credential(existing);
        throw std::invalid_argument("This key version already exists. Choose a new version.");
    }

    if (GetLastError() != ERROR_NOT_FOUND)
    {
        throw std::runtime_error("Cannot check the Windows bundle credential");
    }

    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = name.data();
    credential.CredentialBlobSize = static_cast<DWORD>(key.bytes.size());
    credential.CredentialBlob = reinterpret_cast<BYTE*>(const_cast<std::byte*>(key.bytes.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&credential, 0))
    {
        throw std::runtime_error("Cannot provision the Windows bundle credential");
    }
}
} // namespace atlas::application
