/** @file @brief Process-host provisioned bundle credentials on portable builds. */
#include <atlas/application/bundle_settings.hpp>
#include <cstdlib>

namespace atlas::application
{
/// @brief Bind the external environment lookup to the supplied project.
asset_crypto::key_provider project_bundle_keys(assets::namespace_id space)
{
    return [space](asset_crypto::key_id id) -> std::shared_ptr<const asset_crypto::secret>
    {
        const auto name = assets::try_format_namespace(space);
        if (!name.has_value() || !id)
        {
            return {};
        }

        const auto variable = "ATLAS_BUNDLE_KEY_" + *name.value_if() + "_" + std::to_string(id);
        if (const auto* value = std::getenv(variable.c_str()))
        {
            auto key = std::make_shared<asset_crypto::secret>();
            return decode_bundle_key(value, *key) ? key : nullptr;
        }

        return {};
    };
}

/// @brief Report unavailable persistent provisioning in portable builds.
bool provision_bundle_key(assets::namespace_id, asset_crypto::key_id, const asset_crypto::secret&)
{
    return false;
}
} // namespace atlas::application
