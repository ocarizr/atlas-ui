/** @file @brief Versioned external project layout with descriptor-relative authorization. */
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
    using directories = std::map<std::string, std::filesystem::path, std::less<>>;

    [[nodiscard]] const std::filesystem::path& root() const noexcept
    {
        return root_;
    }

    [[nodiscard]] std::filesystem::path catalog() const;

    [[nodiscard]] const directories& source_roots() const noexcept
    {
        return sources_;
    }

    [[nodiscard]] const std::filesystem::path& source_root(std::string_view key) const;
    [[nodiscard]] const std::filesystem::path& area(std::string_view key) const;

  private:
    friend project_descriptor parse_project_descriptor(std::string_view source,
                                                       const std::filesystem::path& descriptor);
    std::filesystem::path root_;
    directories sources_;
    directories areas_;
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
