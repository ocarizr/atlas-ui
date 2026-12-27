/** @file @brief Launch metadata adjacent to a packaged game executable. */
#pragma once
#include <atlas/application/package_launch.hpp>

namespace atlas::application
{
/// @brief Return the actual executable folder on Windows, including Unicode paths.
std::optional<std::filesystem::path> game_directory(const char* executable);
} // namespace atlas::application
