/**
 * @file
 * @brief Versioned external project layout with descriptor-relative authorization.
 */
#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace atlas::application
{
/// @brief An immutable validated layout. Catalog keys are independent of directory names.
class project_descriptor
{
  public:
    /// @brief Absolute directories keyed by their schema or catalog names.
    using directories = std::map<std::string, std::filesystem::path, std::less<>>;

    project_descriptor() = default;                          ///< Start with an empty layout.
    project_descriptor(const project_descriptor&) = default; ///< Copy the resolved directories.
    /// @brief Moving the directory maps can allocate on Windows.
    project_descriptor(project_descriptor&&) noexcept(false) = default;
    project_descriptor& operator=(const project_descriptor&) = default; ///< Copy the layout.
    project_descriptor& operator=(project_descriptor&&) = default;      ///< Transfer the layout.

    /// @brief Return the canonical directory that contains the descriptor.
    [[nodiscard]] const std::filesystem::path& root() const noexcept
    {
        return root_;
    }

    /// @brief Resolve the project-owned catalog path.
    [[nodiscard]] std::filesystem::path catalog() const;

    /// @brief Return the complete typed source map used to bind a catalog.
    [[nodiscard]] const directories& source_roots() const noexcept
    {
        return sources_;
    }

    /// @brief Find the directory for a stable catalog root key.
    [[nodiscard]] const std::filesystem::path& source_root(std::string_view key) const;
    /// @brief Find a project-owned directory by its schema key.
    [[nodiscard]] const std::filesystem::path& area(std::string_view key) const;

  private:
    friend
        /// @brief Allow the parser to populate the layout only after validating its fields.
        project_descriptor
        parse_project_descriptor(std::string_view source, const std::filesystem::path& descriptor);
    std::filesystem::path root_; ///< Canonical descriptor directory.
    directories sources_;        ///< Catalog keys mapped to authorized source paths.
    directories areas_;          ///< Independent owners of other project directories.
};

/// @brief Require a descendant and reject traversal, symlinks, and reparse aliases.
[[nodiscard]] std::filesystem::path authorize_project_path(const std::filesystem::path& root,
                                                           const std::filesystem::path& path);
/// @brief Authorize an asset path by its resolved type root, including the path from project root.
[[nodiscard]] std::filesystem::path authorize_project_source(const project_descriptor& project,
                                                             std::string_view key,
                                                             const std::filesystem::path& path);

/// @brief Validate schema, ownership, and the available filesystem metadata without writes.
[[nodiscard]] project_descriptor parse_project_descriptor(std::string_view source,
                                                          const std::filesystem::path& descriptor);
/// @brief Read bounded bootstrap metadata from the explicitly selected descriptor.
[[nodiscard]] project_descriptor load_project_descriptor(const std::filesystem::path& descriptor);
} // namespace atlas::application
