/**
 * @file
 * @brief Non-secret project packaging policy and project-scoped credential lookup.
 */
#pragma once
#include <atlas/application/project_descriptor.hpp>
#include <atlas/asset_crypto/bundle_cipher.hpp>
#include <atlas/assets/catalog.hpp>

namespace atlas::application
{
/// @brief Public packaging policy associated with a project.
struct bundle_settings
{
    /// @brief Required package-wide authenticated encryption suite.
    asset_crypto::suite algorithm = asset_crypto::suite::none;
    /// @brief Default immutable credential version.
    asset_crypto::key_id default_key{};
    /// @brief Optional credential version overrides by authored asset type.
    std::map<assets::asset_type, asset_crypto::key_id> type_keys{};
    /// @brief Compare all persisted policy fields.
    bool operator==(const bundle_settings&) const = default;
};

/// @brief Resolve the reserved settings path through project authorization.
[[nodiscard]] std::optional<std::filesystem::path>
bundle_settings_path(const project_descriptor& project);
/// @brief Parse the versioned policy without accepting secret material.
[[nodiscard]] std::optional<bundle_settings> parse_bundle_settings(std::string_view yaml);
/// @brief Serialize a validated policy for editor publication.
[[nodiscard]] std::optional<std::string> write_bundle_settings(const bundle_settings& settings);
/// @brief Read the public policy or return the disabled default.
[[nodiscard]] std::optional<bundle_settings>
load_bundle_settings(const project_descriptor& project);

/// @brief Resolve credentials provisioned for this project by the process host or OS vault.
[[nodiscard]] asset_crypto::key_provider project_bundle_keys(assets::namespace_id space);
/// @brief Provision a new version in the OS vault. Existing IDs cannot be overwritten.
[[nodiscard]] bool provision_bundle_key(assets::namespace_id space, asset_crypto::key_id id,
                                        const asset_crypto::secret& key);
/// @brief Parse exactly 64 hex digits from a masked or externally provisioned credential.
[[nodiscard]] bool decode_bundle_key(std::string_view hex, asset_crypto::secret& key);
/// @brief Parse a strictly positive unsigned 32-bit credential version.
[[nodiscard]] std::optional<asset_crypto::key_id> parse_key_id(std::string_view text);
} // namespace atlas::application
