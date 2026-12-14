/** @file @brief Isolated file copies of the frozen plain 1.0 compatibility package. */
#pragma once
#include "../asset_bundles/plain_v1.hpp"
#include "temporary_assets.hpp"
#include <atlas/streaming/catalog_streamer.hpp>
#include <charconv>
#include <gtest/gtest.h>

namespace atlas::streaming::tests
{
/// @brief Fully decoded fixture files in manifest/member order.
using package_bytes = std::array<std::vector<std::uint8_t>, asset_bundles::plain_v1.size()>;

/// @brief Decode independent wire compatibility vectors.
template <std::size_t Size> auto decode_fixture(const std::array<std::string_view, Size>& source)
{
    std::array<std::vector<std::uint8_t>, Size> files;
    for (std::size_t index = 0; index < files.size(); ++index)
    {
        const auto hex = source[index];
        for (std::size_t offset = 0; offset < hex.size(); offset += 2)
        {
            unsigned value{};
            const auto parsed =
                std::from_chars(hex.data() + offset, hex.data() + offset + 2, value, 16);
            EXPECT_EQ(parsed.ec, std::errc{});
            files[index].push_back(static_cast<std::uint8_t>(value));
        }
    }

    return files;
}

/// @brief Decode the plain compatibility package.
inline package_bytes fixture_bytes()
{
    return decode_fixture(asset_bundles::plain_v1);
}

/// @brief Write an isolated copy of an intact or deliberately damaged package.
template <std::size_t Size = asset_bundles::plain_v1.size()>
inline void
write_package(const std::filesystem::path& directory,
              const std::array<std::vector<std::uint8_t>, Size>& files = fixture_bytes())
{
    for (std::size_t index = 0; index < files.size(); ++index)
    {
        const auto name = index == 0 ? "manifest.bin" : "bundle_" + std::to_string(index) + ".bin";
        std::ofstream file{directory / name, std::ios::binary};
        const auto& bytes = files[index];
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(file);
    }
}

/// @brief Persistent localization fixture identity shared with the authored sources.
inline assets::asset_ref fixture_reference()
{
    return {assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"),
            assets::asset_type::localization};
}
} // namespace atlas::streaming::tests
