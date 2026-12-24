/** @file @brief Bounded public project bundle policy with strict YAML validation. */
#include <atlas/application/bundle_settings.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <charconv>
#include <stdexcept>
#include <yaml-cpp/yaml.h>

namespace atlas::application
{
namespace
{
/// @brief Maximum accepted public settings document size.
constexpr std::size_t settings_limit = 4096;

/// @brief Report rejected policy fields through the settings API.
void require_policy(bool valid)
{
    if (!valid)
    {
        throw std::invalid_argument("Invalid project bundle encryption policy");
    }
}

/// @brief Enforce the relationship between the suite and configured credential versions.
void validate(const bundle_settings& settings)
{
    require_policy(settings.algorithm == asset_crypto::suite::none
                       ? !settings.default_key && settings.type_keys.empty()
                       : asset_crypto::supported(settings.algorithm) && settings.default_key);
}
} // namespace

/// @brief Read a decimal version without accepting signs or trailing data.
asset_crypto::key_id parse_key_id(std::string_view text)
{
    if (text.empty())
    {
        throw std::invalid_argument("Key version must be an integer from 1 to 4294967295");
    }

    asset_crypto::key_id value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value == 0)
    {
        throw std::invalid_argument("Key version must be an integer from 1 to 4294967295");
    }

    return value;
}

/// @brief Authorize the reserved sidecar before opening it.
std::filesystem::path bundle_settings_path(const project_descriptor& project)
{
    return authorize_project_path(project.root(), project.root() / "bundle-encryption.yaml");
}

/// @brief Reject unknown fields, duplicate assignments and inconsistent policies.
bundle_settings parse_bundle_settings(std::string_view yaml)
{
    if (yaml.empty() || yaml.size() > settings_limit)
    {
        throw std::invalid_argument("Invalid project bundle settings size");
    }

    try
    {
        const auto documents = YAML::LoadAll(std::string{yaml});
        if (documents.size() != 1 || !documents.front().IsMap() || documents.front().size() > 4)
        {
            throw std::invalid_argument("Invalid project bundle settings document");
        }

        std::map<std::string, YAML::Node> fields;
        for (const auto& entry : documents.front())
        {
            if (!entry.first.IsScalar() ||
                !fields.emplace(entry.first.Scalar(), entry.second).second)
            {
                throw std::invalid_argument("Invalid or duplicate project bundle settings field");
            }
        }

        if (fields.at("version").as<std::string>() != "1")
        {
            throw std::invalid_argument("Unsupported project bundle settings version");
        }

        const auto algorithm = asset_crypto::parse_suite(fields.at("suite").as<std::string>());
        require_policy(algorithm.has_value());
        bundle_settings result{*algorithm.value_if()};
        fields.erase("version");
        fields.erase("suite");
        if (const auto key = fields.extract("default_key"); !key.empty())
        {
            result.default_key = parse_key_id(key.mapped().as<std::string>());
        }

        if (const auto keys = fields.extract("type_keys"); !keys.empty())
        {
            const auto& assignments = keys.mapped();
            if (!assignments.IsMap() || assignments.size() > 16)
            {
                throw std::invalid_argument("Expected a map of bundle key versions by asset type");
            }

            for (const auto& entry : assignments)
            {
                if (!result.type_keys
                         .emplace(assets::parse_type(entry.first.as<std::string>()),
                                  parse_key_id(entry.second.as<std::string>()))
                         .second)
                {
                    throw std::invalid_argument("Duplicate bundle key assignment");
                }
            }
        }

        if (!fields.empty())
        {
            throw std::invalid_argument("Unknown project bundle settings field");
        }

        validate(result);
        return {result.algorithm, result.default_key, std::move(result.type_keys)};
    }
    catch (const YAML::Exception&)
    {
        throw std::invalid_argument("Invalid values in project bundle settings");
    }
    catch (const std::out_of_range&)
    {
        throw std::invalid_argument("Missing project bundle settings version or suite");
    }
}

/// @brief Emit only the suite and public credential versions.
std::string write_bundle_settings(const bundle_settings& settings)
{
    validate(settings);
    const auto name = asset_crypto::suite_name(settings.algorithm);
    require_policy(name.has_value());
    YAML::Emitter output;
    output << YAML::BeginMap << YAML::Key << "version" << YAML::Value << 1 << YAML::Key << "suite"
           << YAML::Value << std::string{*name.value_if()};
    if (settings.default_key)
    {
        output << YAML::Key << "default_key" << YAML::Value << settings.default_key;
    }

    if (!settings.type_keys.empty())
    {
        output << YAML::Key << "type_keys" << YAML::Value << YAML::BeginMap;
        for (const auto& [type, key] : settings.type_keys)
        {
            if (!key)
            {
                throw std::invalid_argument("Invalid bundle key assignment");
            }

            output << YAML::Key << std::string{assets::format_type(type)} << YAML::Value << key;
        }

        output << YAML::EndMap;
    }

    output << YAML::EndMap;
    return std::string{output.c_str()} + '\n';
}

/// @brief Load a bounded policy from the selected project.
bundle_settings load_bundle_settings(const project_descriptor& project)
{
    const auto path = bundle_settings_path(project);
    const auto content = streaming::read_bootstrap(path, settings_limit);
    if (const auto* error = content.error_if())
    {
        if (*error == streaming::storage_errc::missing)
        {
            return {};
        }

        throw std::invalid_argument("Cannot read project bundle settings within their size limit");
    }

    return parse_bundle_settings(*content.value_if());
}
} // namespace atlas::application
