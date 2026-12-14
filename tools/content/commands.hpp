/** @file @brief Shared argument contract for the offline content tools. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <filesystem>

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
};

/// @brief Build and publish the versioned cooked directory.
void cook(const arguments& args);
/// @brief Assemble and publish a runtime package from a verified cooked directory.
void package(const arguments& args);

/// @brief Shared help, argument validation and failure-to-exit-status translation.
int run(int argc, char** argv, void (*command)(const arguments&), bool cooking);
} // namespace atlas::content_tools
