/** @file @brief Command-line validation shared by cooking and packaging. */
#include "commands.hpp"
#include <iostream>
#include <span>
#include <stdexcept>

namespace atlas::content_tools
{
namespace
{
/// @brief Take one required option value, rejecting an omitted value before dispatch.
std::string_view take(std::span<char*>::iterator& current, std::span<char*>::iterator end)
{
    if (current == end || std::string_view{*current}.empty() ||
        std::string_view{*current}.starts_with("--"))
    {
        throw std::invalid_argument("Missing option value");
    }

    return *current++;
}

/// @brief Read the explicit flags for the selected offline command.
arguments parse(std::span<char*> options, bool cooking)
{
    arguments result;
    bool has_profile = false;
    auto current = options.begin();
    while (current != options.end())
    {
        const std::string_view key = *current++;
        if (key == (cooking ? "--project" : "--input") && result.input.empty())
        {
            result.input = take(current, options.end());
        }
        else if (key == "--output" && result.output.empty())
        {
            result.output = take(current, options.end());
        }
        else if (cooking && key == "--root" && result.roots.size() < 4096)
        {
            const auto type = assets::parse_type(take(current, options.end()));
            result.roots.push_back({assets::parse_id(take(current, options.end())), type});
        }
        else if (cooking && key == "--incremental" && !result.incremental)
        {
            result.incremental = true;
        }
        else if (cooking && key == "--previous" && result.previous.empty())
        {
            result.previous = take(current, options.end());
        }
        else if (!cooking && key == "--encrypt-project" && result.encryption_project.empty())
        {
            result.encryption_project = take(current, options.end());
        }
        else if (!cooking && key == "--profile" && !has_profile)
        {
            const auto value = take(current, options.end());
            if (value != "plain" && value != "zstd")
            {
                throw std::invalid_argument(
                    "Unsupported packaging profile; available: plain, zstd");
            }

            has_profile = true;
            result.compress = value == "zstd";
        }
        else
        {
            throw std::invalid_argument("Unknown, duplicate or excessive option: " +
                                        std::string{key});
        }
    }

    if (result.input.empty() || result.output.empty() ||
        (cooking ? result.roots.empty() : !has_profile))
    {
        throw std::invalid_argument("Required options are missing");
    }

    return result;
}
} // namespace

/// @brief Report argument and build failures through separate stable process exit statuses.
int run(int argc, char** argv, void (*command)(const arguments&), bool cooking)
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

    arguments args;
    try
    {
        args = parse({argv + 1, static_cast<std::size_t>(argc - 1)}, cooking);
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n' << usage << '\n';
        return 2;
    }

    try
    {
        command(args);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << (cooking ? "atlas_cook: " : "atlas_package: ") << error.what() << '\n';
        return 1;
    }
}
} // namespace atlas::content_tools
