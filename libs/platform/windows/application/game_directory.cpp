/** @file @brief Resolve the packaged Windows executable path without using ANSI arguments. */
#include "package_launch.hpp"
#include <Windows.h>
#include <stdexcept>

namespace atlas::application
{
/// @brief Locate the executable independently of argument encoding and the working directory.
std::filesystem::path game_directory(const char*)
{
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
    {
        throw std::runtime_error("Cannot locate the game executable");
    }

    path.resize(length);
    return std::filesystem::path{path}.parent_path();
}
} // namespace atlas::application
