/** @file @brief Versioned launch metadata for a relocatable game distribution. */
#include "package_launch.hpp"
#include <fstream>
#include <stdexcept>
#include <yaml-cpp/yaml.h>

namespace atlas::application
{
namespace
{
constexpr std::streamsize limit = 8192; ///< Bound the launch bootstrap before parsing YAML.
}

/// @brief Validate the bounded launch manifest before mounting runtime content.
package_launch read_package_launch(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary};
    std::string bytes(static_cast<std::size_t>(limit + 1), '\0');
    input.read(bytes.data(), limit + 1);
    const auto count = input.gcount();
    if (input.bad() || count <= 0 || count > limit)
    {
        throw std::invalid_argument("Cannot read package launch metadata");
    }

    bytes.resize(static_cast<std::size_t>(count));
    const auto documents = YAML::LoadAll(bytes);
    if (documents.size() != 1 || !documents.front().IsMap() ||
        (documents.front().size() != 5 && documents.front().size() != 6))
    {
        throw std::invalid_argument("Invalid package launch metadata");
    }

    const auto& node = documents.front();
    if (node["format"].as<unsigned>() != 1)
    {
        throw std::invalid_argument("Unsupported package launch metadata version");
    }

    package_launch launch{node["name"].as<std::string>(), node["version"].as<std::string>(),
                          assets::parse_id(node["flow"].as<std::string>()),
                          node["encrypted"].as<bool>()};
    if (node.size() != (node["palette"] ? 6U : 5U))
    {
        throw std::invalid_argument("Unknown package launch metadata field");
    }

    if (const auto palette = node["palette"])
    {
        launch.palette = assets::parse_id(palette.as<std::string>());
        if (launch.palette->space != launch.flow.space)
        {
            throw std::invalid_argument(
                "Package palette and startup Flow must belong to one project");
        }
    }

    return launch;
}

/// @brief Emit only the public metadata needed to start the distributed game.
std::string write_package_launch(const package_launch& launch)
{
    YAML::Emitter output;
    output << YAML::BeginMap << YAML::Key << "format" << YAML::Value << 1 << YAML::Key << "name"
           << YAML::Value << launch.name << YAML::Key << "version" << YAML::Value << launch.version
           << YAML::Key << "flow" << YAML::Value << assets::format_id(launch.flow) << YAML::Key
           << "encrypted" << YAML::Value << launch.encrypted;
    if (launch.palette)
    {
        output << YAML::Key << "palette" << YAML::Value << assets::format_id(*launch.palette);
    }

    output << YAML::EndMap;
    return output.c_str();
}

#ifndef ATLAS_NATIVE_GAME_PATH
/// @brief Resolve the executable directory when native Windows services are unavailable.
std::filesystem::path game_directory(const char* executable)
{
    return std::filesystem::absolute(executable).parent_path();
}
#endif
} // namespace atlas::application
