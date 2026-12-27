/** @file @brief Checked game command-line admission before mounting any project content. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <atlas/diagnostics/services.hpp>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>

namespace atlas::application
{
/// @brief Startup options shared by graphics and project launch.
struct renderer_options
{
    bool smoke = false;             ///< Exit after presenting the smoke frames.
    bool warp = false;              ///< Select software rendering.
    bool help = false;              ///< Print supported arguments.
    std::filesystem::path project;  ///< Explicit external descriptor path.
    std::filesystem::path manifest; ///< Explicit packaged asset manifest.
    std::optional<assets::namespace_id>
        encrypted_project;                ///< Trusted namespace for encrypted launch.
    std::string_view startup;             ///< Startup UI identity for a generic executable.
    std::optional<assets::asset_id> flow; ///< Startup graph identity.
    std::filesystem::path profile;        ///< Explicit trace output for instrumented builds.
};

/// @brief Command-line policy failures diagnosed by the composition root.
enum class launch_errc : std::uint8_t
{
    unknown_argument,    ///< Unrecognized switch.
    missing_value,       ///< Missing or repeated option.
    invalid_identity,    ///< Invalid namespace or asset identifier.
    conflicting_roots,   ///< Development and packaged roots are mutually exclusive.
    missing_manifest,    ///< Encrypted content requires a manifest.
    conflicting_startup, ///< Flow selection requires a package without a competing UI.
    missing_startup      ///< A manifest alone has no selected entry.
};

using parsed_launch =
    result<renderer_options, launch_errc>; ///< Arguments validated before startup.

/// @brief Finish root, startup identity and manifest validation before launching.
inline parsed_launch validate_renderer_options(renderer_options options)
{
    if (!options.project.empty() && !options.manifest.empty())
    {
        return parsed_launch::failure(launch_errc::conflicting_roots);
    }

    if (options.encrypted_project && options.manifest.empty())
    {
        return parsed_launch::failure(launch_errc::missing_manifest);
    }

    if (options.flow && (!options.startup.empty() || options.manifest.empty()))
    {
        return parsed_launch::failure(launch_errc::conflicting_startup);
    }

    if (!options.help && !options.manifest.empty() && options.startup.empty() && !options.flow)
    {
        return parsed_launch::failure(launch_errc::missing_startup);
    }

    if (!options.startup.empty() && !assets::try_parse_id(options.startup).has_value())
    {
        return parsed_launch::failure(launch_errc::invalid_identity);
    }

    return parsed_launch::success(std::move(options));
}

/// @brief Consume option pairs once without opening files or constructing any native service.
inline parsed_launch parse_renderer_options(std::span<const char* const> arguments,
                                            std::string_view startup_ui)
{
    renderer_options options;
    options.startup = startup_ui;
    for (std::size_t index = 0; index < arguments.size(); ++index)
    {
        const std::string_view key = arguments[index];
        if (key == "--graphics-smoke-test" || key == "--smoke-test")
        {
            options.smoke = true;
            continue;
        }

        if (key == "--warp")
        {
            options.warp = true;
            continue;
        }

        if (key == "--help")
        {
            options.help = true;
            continue;
        }

        if (key != "--project" && key != "--bundle" && key != "--encrypted-project" &&
            key != "--startup-ui" && key != "--startup-flow" &&
            !(key == "--profile-output" && diagnostics::instrumentation_enabled))
        {
            return parsed_launch::failure(launch_errc::unknown_argument);
        }

        ++index;
        const std::string_view value = index < arguments.size() ? arguments[index] : "";
        if (value.empty() || value.starts_with("--"))
        {
            return parsed_launch::failure(launch_errc::missing_value);
        }

        if (key == "--project" && options.project.empty())
        {
            options.project = value;
        }
        else if (key == "--bundle" && options.manifest.empty())
        {
            options.manifest = value;
        }
        else if (key == "--startup-ui" && options.startup.empty())
        {
            options.startup = value;
        }
        else if (key == "--profile-output" && options.profile.empty())
        {
            options.profile = value;
        }
        else if (key == "--encrypted-project" && !options.encrypted_project)
        {
            const auto space = assets::try_parse_namespace(value);
            if (!space.has_value())
            {
                return parsed_launch::failure(launch_errc::invalid_identity);
            }

            options.encrypted_project = *space.value_if();
        }
        else if (key == "--startup-flow" && !options.flow)
        {
            const auto entry = assets::try_parse_id(value);
            if (!entry.has_value())
            {
                return parsed_launch::failure(launch_errc::invalid_identity);
            }

            options.flow = *entry.value_if();
        }
        else
        {
            return parsed_launch::failure(launch_errc::missing_value);
        }
    }

    return validate_renderer_options(std::move(options));
}
} // namespace atlas::application
