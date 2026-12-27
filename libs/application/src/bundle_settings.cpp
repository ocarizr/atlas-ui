/** @file @brief Bounded public project bundle policy with strict YAML validation. */
#include <atlas/application/bundle_settings.hpp>
#include <atlas/application/settings_yaml.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <charconv>

namespace atlas::application
{
namespace
{
/// @brief Maximum accepted public settings document size.
constexpr std::size_t settings_limit = 4096;

/// @brief Enforce the relationship between the suite and configured credential versions.
bool valid(const bundle_settings& settings)
{
    return settings.algorithm == asset_crypto::suite::none
               ? !settings.default_key && settings.type_keys.empty()
               : asset_crypto::supported(settings.algorithm) && settings.default_key;
}
} // namespace

/// @brief Read a decimal version without accepting signs or trailing data.
std::optional<asset_crypto::key_id> parse_key_id(std::string_view text)
{
    if (text.empty())
    {
        return std::nullopt;
    }

    asset_crypto::key_id value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value == 0)
    {
        return std::nullopt;
    }

    return value;
}

/// @brief Authorize the reserved sidecar before opening it.
std::optional<std::filesystem::path> bundle_settings_path(const project_descriptor& project)
{
    return authorize_project_path(project.root(), project.root() / "bundle-encryption.yaml");
}

/// @brief Reject unknown fields, duplicate assignments and inconsistent policies.
std::optional<bundle_settings> parse_bundle_settings(std::string_view yaml)
{
    if (yaml.empty() || yaml.size() > settings_limit)
    {
        return std::nullopt;
    }

    const auto fields = read_yaml(yaml);
    if (!fields || fields->text("version") != "1")
    {
        return std::nullopt;
    }

    const auto algorithm = asset_crypto::parse_suite(fields->text("suite").value_or(""));
    const auto* key = fields->find("default_key");
    const auto* assignments = fields->find("type_keys");
    const auto expected = 2U + (key ? 1U : 0U) + (assignments ? 1U : 0U);
    if (!algorithm.has_value() || fields->fields.size() != expected)
    {
        return std::nullopt;
    }

    bundle_settings result{*algorithm.value_if()};
    if (key)
    {
        const auto id = parse_key_id(key->scalar.value_or(""));
        if (!id)
        {
            return std::nullopt;
        }

        result.default_key = *id;
    }

    if (assignments)
    {
        if (!assignments->is_mapping() || assignments->fields.size() > 16)
        {
            return std::nullopt;
        }

        for (const auto& [name, entry] : assignments->fields)
        {
            const auto type = assets::try_parse_type(name);
            const auto id = parse_key_id(entry.scalar.value_or(""));
            if (!type.has_value() || !id || !result.type_keys.emplace(*type.value_if(), *id).second)
            {
                return std::nullopt;
            }
        }
    }

    if (!valid(result))
    {
        return std::nullopt;
    }

    return result;
}

/// @brief Emit only the suite and public credential versions.
std::optional<std::string> write_bundle_settings(const bundle_settings& settings)
{
    const auto name = asset_crypto::suite_name(settings.algorithm);
    if (!valid(settings) || !name.has_value() || settings.type_keys.size() > 16)
    {
        return std::nullopt;
    }

    std::string output{"version: 1\nsuite: "};
    output += *name.value_if();
    if (settings.default_key)
    {
        output += "\ndefault_key: " + std::to_string(settings.default_key);
    }

    if (!settings.type_keys.empty())
    {
        output += "\ntype_keys:";
        for (const auto& [type, key] : settings.type_keys)
        {
            const auto formatted = assets::try_format_type(type);
            if (!key || !formatted.has_value())
            {
                return std::nullopt;
            }

            output += "\n  ";
            output += *formatted.value_if();
            output += ": " + std::to_string(key);
        }
    }

    return output + '\n';
}

/// @brief Load a bounded policy from the selected project.
std::optional<bundle_settings> load_bundle_settings(const project_descriptor& project)
{
    const auto path = bundle_settings_path(project);
    if (!path)
    {
        return std::nullopt;
    }

    const auto content = streaming::read_bootstrap(*path, settings_limit);
    if (const auto* error = content.error_if())
    {
        if (*error == streaming::storage_errc::missing)
        {
            return bundle_settings{};
        }

        return std::nullopt;
    }

    return parse_bundle_settings(*content.value_if());
}
} // namespace atlas::application
