/** @file @brief Checked launch metadata for a relocatable game distribution. */
#include <algorithm>
#include <array>
#include <atlas/application/package_launch.hpp>
#include <atlas/application/settings_yaml.hpp>
#include <atlas/streaming/bootstrap.hpp>

namespace atlas::application
{
namespace
{
constexpr std::size_t limit = 8192; ///< Maximum bytes admitted before decoding launch settings.

/// @brief Preserve standard YAML true and false spellings.
std::optional<bool> boolean(std::string_view value)
{
    constexpr std::array yes{"y",    "Y",    "yes", "Yes", "YES", "true",
                             "True", "TRUE", "on",  "On",  "ON"};
    constexpr std::array no{"n",     "N",     "no",  "No",  "NO", "false",
                            "False", "FALSE", "off", "Off", "OFF"};
    if (std::ranges::find(yes, value) != yes.end())
    {
        return true;
    }

    if (std::ranges::find(no, value) != no.end())
    {
        return false;
    }

    return std::nullopt;
}
} // namespace

/// @brief Reject malformed metadata before publishing a launch configuration.
std::optional<package_launch> read_package_launch(const std::filesystem::path& path)
{
    const auto bytes = streaming::read_bootstrap(path, limit);
    if (!bytes.has_value())
    {
        return std::nullopt;
    }

    const auto node = read_yaml(*bytes.value_if());
    if (!node || node->text("format") != "1" ||
        node->fields.size() != (node->find("palette") ? 6U : 5U))
    {
        return std::nullopt;
    }

    const auto name = node->text("name");
    const auto version = node->text("version");
    const auto flow = assets::try_parse_id(node->text("flow").value_or(""));
    const auto encrypted = boolean(node->text("encrypted").value_or(""));
    if (!name || !version || !flow.has_value() || !encrypted)
    {
        return std::nullopt;
    }

    package_launch launch{std::string{*name}, std::string{*version}, *flow.value_if(), *encrypted};
    if (const auto* palette = node->find("palette"))
    {
        const auto id = assets::try_parse_id(palette->scalar.value_or(""));
        if (!id.has_value() || id.value_if()->space != launch.flow.space)
        {
            return std::nullopt;
        }

        launch.palette = *id.value_if();
    }

    return launch;
}

/// @brief Emit only the public metadata needed to start the game.
std::optional<std::string> write_package_launch(const package_launch& launch)
{
    const auto flow = assets::try_format_id(launch.flow);
    if (!flow.has_value())
    {
        return std::nullopt;
    }

    auto output = "format: 1\nname: " + quote_yaml(launch.name) +
                  "\nversion: " + quote_yaml(launch.version) + "\nflow: " + *flow.value_if() +
                  "\nencrypted: " + (launch.encrypted ? "true" : "false");
    if (launch.palette)
    {
        const auto id = assets::try_format_id(*launch.palette);
        if (!id.has_value() || launch.palette->space != launch.flow.space)
        {
            return std::nullopt;
        }

        output += "\npalette: " + *id.value_if();
    }

    if (output.size() > limit)
    {
        return std::nullopt;
    }

    return output;
}
} // namespace atlas::application
