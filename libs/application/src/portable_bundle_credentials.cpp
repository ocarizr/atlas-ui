/** @file @brief Process-host provisioned bundle credentials on portable builds. */
#include <atlas/application/bundle_settings.hpp>
#include <cstdlib>
#include <stdexcept>

namespace atlas::application
{
/// @brief Bind the external environment lookup to the supplied project.
asset_crypto::key_provider project_bundle_keys(assets::namespace_id space)
{
    return [space](asset_crypto::key_id id) -> std::shared_ptr<const asset_crypto::secret>
    {
        const auto variable =
            "ATLAS_BUNDLE_KEY_" + assets::format_namespace(space) + "_" + std::to_string(id);
        if (const auto* value = std::getenv(variable.c_str()))
        {
            auto key = std::make_shared<asset_crypto::secret>();
            decode_bundle_key(value, *key);
            return key;
        }

        return {};
    };
}

/// @brief Report unavailable persistent provisioning in portable builds.
void provision_bundle_key(assets::namespace_id, asset_crypto::key_id, const asset_crypto::secret&)
{
    throw std::runtime_error("Local bundle credential provisioning requires Windows integration");
}
} // namespace atlas::application
