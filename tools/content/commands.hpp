/** @file @brief Shared argument contract for the offline content tools. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <filesystem>
#include <optional>

namespace atlas::content_tools
{
/// @brief Paths and selection validated by the command-line composition root.
struct arguments
{
    std::filesystem::path input;              ///< Project descriptor or cooked generation.
    std::filesystem::path output;             ///< Immutable output generation.
    std::vector<assets::asset_ref> roots;     ///< Explicit selection for cooking.
    std::filesystem::path encryption_project; ///< Opt in using this project's encryption settings.
    bool compress = false;                    ///< Opt into the Zstandard bundle profile.
    bool incremental = false;                 ///< Emit a reusable cook index.
    std::filesystem::path previous{};         ///< Optional prior cooked generation, read only.
};

/// @brief Build and publish the versioned cooked directory.
void cook(const arguments& args);

/// @brief Captures generated from authoring state without persisting generated source files.
struct project_sources
{
    std::string_view flow;    ///< Compiled Flow XML or empty when using a catalog Flow root.
    std::string_view palette; ///< Captured project palette XML, when available.
};

/// @brief IDs assigned to generated startup assets in this cook only.
struct cooked_project
{
    std::optional<assets::asset_id> flow;    ///< Generated Flow, if supplied.
    std::optional<assets::asset_id> palette; ///< Generated project palette, if supplied.
};

/// @brief Cook saved assets together with explicitly supplied authoring captures.
cooked_project cook_project(const arguments& args, const project_sources& sources);
/// @brief Assemble and publish a runtime package from a verified cooked directory.
void package(const arguments& args);

/// @brief Shared help, argument validation and failure-to-exit-status translation.
int run(int argc, char** argv, void (*command)(const arguments&), bool cooking);
} // namespace atlas::content_tools
