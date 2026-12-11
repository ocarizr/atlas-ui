/** @file @brief Project containment and portable path syntax. */
#include "project_path.hpp"
#include <algorithm>
#include <atlas/application/project_descriptor.hpp>
#include <stdexcept>

namespace atlas::application
{
namespace
{
/// @brief Fold ASCII path characters without depending on the process locale.
std::string fold(std::string value)
{
    std::ranges::transform(value, value.begin(),
                           [](char letter)
                           {
                               return letter >= 'A' && letter <= 'Z'
                                          ? static_cast<char>(letter + ('a' - 'A'))
                                          : letter;
                           });
    return value;
}

/// @brief Compare path components as UTF-8 with an ASCII case fold.
bool same_component(const std::filesystem::path& a, const std::filesystem::path& b)
{
    const auto left = a.generic_u8string();
    const auto right = b.generic_u8string();
    return fold({left.begin(), left.end()}) == fold({right.begin(), right.end()});
}
} // namespace

/// @brief Reject ambiguous filesystem syntax before comparing paths.
bool project_paths::portable_segment(std::string_view value)
{
    if (value.empty() || value.size() > 255 || value.ends_with('.') ||
        value.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") !=
            std::string_view::npos)
    {
        return false;
    }

    const auto name = fold(std::string{value});
    const auto stem = std::string_view{name}.substr(0, name.find('.'));
    return name != ".git" && stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
           !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
             stem.back() >= '0' && stem.back() <= '9');
}

/// @brief Test ancestor or equality by complete path components.
bool project_paths::covers(const std::filesystem::path& directory,
                           const std::filesystem::path& path)
{
    const auto difference =
        std::mismatch(directory.begin(), directory.end(), path.begin(), path.end(), same_component);
    return difference.first == directory.end();
}

/// @brief Validate descendant paths and reject filesystem aliases.
std::filesystem::path authorize_project_path(const std::filesystem::path& root,
                                             const std::filesystem::path& path)
{
    const auto relative = path.lexically_relative(root);
    if (!root.is_absolute() || !path.is_absolute() || relative.empty() ||
        relative.has_root_path() || relative == ".")
    {
        throw std::invalid_argument("Expected a path inside the authorized project directory");
    }

    auto current = root;
    for (const auto& part : relative)
    {
        if (!project_paths::portable_segment(part.generic_string()))
        {
            throw std::invalid_argument("Invalid project path component");
        }

        current /= part;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(current)))
        {
            throw std::invalid_argument("Project paths cannot traverse symbolic links");
        }
    }

    const auto resolved = std::filesystem::weakly_canonical(current);
    if (!project_paths::covers(current, resolved) || !project_paths::covers(resolved, current))
    {
        throw std::invalid_argument("Project paths cannot traverse filesystem aliases");
    }

    return current;
}

/// @brief Authorize a source path against both the project and its type root.
std::filesystem::path authorize_project_source(const project_descriptor& project,
                                               std::string_view key,
                                               const std::filesystem::path& path)
{
    const auto actual = authorize_project_path(project.root(), path);
    const auto& root = project.source_root(key);
    if (!project_paths::covers(root, actual) || project_paths::covers(actual, root))
    {
        throw std::invalid_argument("Asset path is outside its project source root");
    }

    return actual;
}
} // namespace atlas::application
