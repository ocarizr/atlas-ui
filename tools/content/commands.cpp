/** @file @brief Command-line validation shared by cooking and packaging. */
#include "commands.hpp"
#include <atlas/result/result.hpp>
#include <iostream>
#include <span>

namespace atlas::content_tools
{
namespace
{
using parse_result = result<arguments, std::string>; ///< Owned request or usage diagnostic.

/// @brief Take one required option value, rejecting an omitted value before dispatch.
std::string_view take(std::span<char*>::iterator& current, std::span<char*>::iterator end)
{
    if (current == end || std::string_view{*current}.empty() ||
        std::string_view{*current}.starts_with("--"))
    {
        return {};
    }

    return *current++;
}

/// @brief Read the explicit flags for the selected offline command.
parse_result parse(std::span<char*> options, bool cooking)
{
    arguments result;
    bool has_profile = false;
    auto current = options.begin();
    while (current != options.end())
    {
        const std::string_view key = *current++;
        if (cooking && key == "--incremental" && !result.incremental)
        {
            result.incremental = true;
            continue;
        }

        std::filesystem::path* path = nullptr;
        if (key == (cooking ? "--project" : "--input"))
        {
            path = &result.input;
        }
        else if (key == "--output")
        {
            path = &result.output;
        }
        else if (cooking && key == "--previous")
        {
            path = &result.previous;
        }
        else if (!cooking && key == "--encrypt-project")
        {
            path = &result.encryption_project;
        }

        const bool root = cooking && key == "--root" && result.roots.size() < 4096;
        const bool profile = !cooking && key == "--profile" && !has_profile;
        if (!root && !profile && (!path || !path->empty()))
        {
            return parse_result::failure("Unknown, duplicate or excessive option: " +
                                         std::string{key});
        }

        const auto value = take(current, options.end());
        if (value.empty())
        {
            return parse_result::failure(std::string{"Missing option value for "} +
                                         std::string{key});
        }

        if (path)
        {
            *path = value;
        }
        else if (root)
        {
            const auto id = take(current, options.end());
            if (id.empty())
            {
                return parse_result::failure(std::string{"Missing asset ID for --root"});
            }

            const auto type = assets::try_parse_type(value);
            const auto identity = assets::try_parse_id(id);
            if (!type.has_value() || !identity.has_value())
            {
                return parse_result::failure(std::string{"Invalid asset type or ID for --root"});
            }

            result.roots.push_back({*identity.value_if(), *type.value_if()});
        }
        else
        {
            if (value != "plain" && value != "zstd")
            {
                return parse_result::failure(
                    std::string{"Unsupported packaging profile; available: plain, zstd"});
            }

            has_profile = true;
            result.compress = value == "zstd";
        }
    }

    if (result.input.empty() || result.output.empty() ||
        (cooking ? result.roots.empty() : !has_profile))
    {
        return parse_result::failure(std::string{"Required options are missing"});
    }

    return parse_result::success(std::move(result));
}
} // namespace

/// @brief Report argument and build failures through separate stable process exit statuses.
int run(int argc, char** argv, bool (*command)(const arguments&), bool cooking)
{
    const auto usage = cooking ? "atlas_cook --project <descriptor> --root <type> <id> "
                                 "[--root <type> <id> ...] --output <directory> "
                                 "[--incremental] [--previous <cooked directory>]"
                               : "atlas_package --input <cooked directory> --output <directory> "
                                 "--profile <plain|zstd> [--encrypt-project <descriptor>]";
    if (argc == 2 && std::string_view{argv[1]} == "--help")
    {
        std::cout << usage << '\n';
        return 0;
    }

    auto parsed = parse({argv + 1, static_cast<std::size_t>(argc - 1)}, cooking);
    if (const auto* error = parsed.error_if())
    {
        std::cerr << *error << '\n' << usage << '\n';
        return 2;
    }

    if (!command(*parsed.value_if()))
    {
        std::cerr << (cooking ? "atlas_cook" : "atlas_package")
                  << ": failed to validate or publish the generation\n";
        return 1;
    }

    return 0;
}
} // namespace atlas::content_tools
