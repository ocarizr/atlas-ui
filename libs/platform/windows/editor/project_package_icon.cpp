/** @file @brief Update the application icon before a distribution becomes visible. */
#include "project_package_icon.hpp"
#include <Windows.h>
#include <algorithm>
#include <cstddef>
#include <fstream>
#include <span>
#include <system_error>
#include <vector>

namespace atlas::editor
{
namespace
{
/// @brief Read the explicitly selected icon with native filename syntax and a fixed byte ceiling.
std::vector<std::byte> read_icon(const std::filesystem::path& icon)
{
    constexpr auto limit = std::streamoff{16} * 1024 * 1024;
    if (!std::filesystem::is_regular_file(icon))
    {
        throw std::invalid_argument("Select a Windows ICO file.");
    }

    std::ifstream input{icon, std::ios::binary | std::ios::ate};
    const std::streamoff extent = input.tellg();
    if (extent < 0 || extent > limit || !input.seekg(0))
    {
        throw std::invalid_argument("Select a readable ICO file no larger than 16 MB.");
    }

    std::vector<std::byte> bytes;
    bytes.resize(static_cast<std::size_t>(extent));
    if ((!bytes.empty() && !input.read(reinterpret_cast<char*>(bytes.data()), extent)) ||
        input.peek() != std::ifstream::traits_type::eof() || input.bad())
    {
        throw std::runtime_error("Cannot read the selected icon.");
    }

    return bytes;
}

/// @brief Decode a little-endian ICO field after the caller checks its extent.
template <typename Integer> Integer number(std::span<const std::byte> bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    for (std::size_t index = 0; index < sizeof(Integer); ++index)
    {
        value |= std::to_integer<std::uint32_t>(bytes[offset + index]) << (8 * index);
    }

    return static_cast<Integer>(value);
}

/// @brief Report the native resource API failure before another call changes it.
[[noreturn]] void resource_error()
{
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                            "Set packaged executable icon");
}
} // namespace

/// @brief Update the staged executable's icon group and its image resources together.
void set_package_icon(const package_icon_files& files)
{
    auto bytes = read_icon(files.icon);
    constexpr std::size_t header_size = 6;
    constexpr std::size_t entry_size = 16;
    constexpr std::size_t group_entry_size = 14;
    constexpr WORD group_id = 101;
    constexpr WORD language = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
    if (bytes.size() < header_size || number<WORD>(bytes, 0) != 0 || number<WORD>(bytes, 2) != 1)
    {
        throw std::invalid_argument("Select a Windows ICO file");
    }

    const auto count = number<WORD>(bytes, 4);
    const auto table_end = header_size + count * entry_size;
    if (!count || count > 64 || bytes.size() < table_end)
    {
        throw std::invalid_argument("Invalid ICO image table");
    }

    const auto update = BeginUpdateResourceW(files.executable.c_str(), FALSE);
    if (!update)
    {
        resource_error();
    }

    try
    {
        std::vector<std::byte> group(header_size + count * group_entry_size);
        std::ranges::copy_n(bytes.begin(), header_size, group.begin());
        for (WORD index = 0; index < count; ++index)
        {
            const auto entry = header_size + index * entry_size;
            const auto size = number<DWORD>(bytes, entry + 8);
            const auto offset = number<DWORD>(bytes, entry + 12);
            if (!size || offset < table_end || offset > bytes.size() ||
                size > bytes.size() - offset)
            {
                throw std::invalid_argument("Invalid ICO image extent");
            }

            const auto id = static_cast<WORD>(200 + index);
            auto* destination = group.data() + header_size + index * group_entry_size;
            std::ranges::copy_n(bytes.data() + entry, 12, destination);
            destination[12] = static_cast<std::byte>(id & 255);
            destination[13] = static_cast<std::byte>(id >> 8);
            if (!UpdateResourceW(update, MAKEINTRESOURCEW(3), MAKEINTRESOURCEW(id), language,
                                 bytes.data() + offset, size))
            {
                resource_error();
            }
        }

        if (!UpdateResourceW(update, MAKEINTRESOURCEW(14), MAKEINTRESOURCEW(group_id), language,
                             group.data(), static_cast<DWORD>(group.size())))
        {
            resource_error();
        }
    }
    catch (...)
    {
        EndUpdateResourceW(update, TRUE);
        throw;
    }

    if (!EndUpdateResourceW(update, FALSE))
    {
        resource_error();
    }
}
} // namespace atlas::editor
