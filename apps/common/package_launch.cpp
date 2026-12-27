/** @file @brief Versioned launch metadata for a relocatable game distribution. */
#include "package_launch.hpp"

namespace atlas::application
{
#ifndef ATLAS_NATIVE_GAME_PATH
/// @brief Resolve the executable directory when native Windows services are unavailable.
std::optional<std::filesystem::path> game_directory(const char* executable)
{
    if (!executable || !*executable)
    {
        return std::nullopt;
    }

    std::error_code error;
    const auto path = std::filesystem::absolute(executable, error);
    if (error)
    {
        return std::nullopt;
    }

    return path.parent_path();
}
#endif
} // namespace atlas::application
