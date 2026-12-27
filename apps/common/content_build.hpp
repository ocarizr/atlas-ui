/** @file @brief Offline content build requests shared by command-line and editor hosts. */
#pragma once
#include <atlas/assets/catalog.hpp>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>

namespace atlas::content_tools
{
/// @brief Inputs selected by a host for a single immutable output generation.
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
[[nodiscard]] std::optional<cooked_project> cook_project(const arguments& args,
                                                         const project_sources& sources);
/// @brief Assemble and publish a runtime package from a verified cooked directory.
[[nodiscard]] bool package(const arguments& args);

/// @brief Borrow a complete file buffer for text parsing.
[[nodiscard]] std::string_view as_text(std::span<const std::byte> bytes);
/// @brief Read one regular file under an authorized directory within its byte budget.
[[nodiscard]] std::optional<std::vector<std::byte>>
read_file(const std::filesystem::path& directory, const std::filesystem::path& name,
          std::size_t limit);
} // namespace atlas::content_tools
