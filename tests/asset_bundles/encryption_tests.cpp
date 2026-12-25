/** @file @brief Authentication and rollback across the writer and runtime bundle boundary. */
#include "../streaming/temporary_assets.hpp"
#include <algorithm>
#include <atlas/asset_bundles/writer.hpp>
#include <atlas/streaming/catalog_streamer.hpp>
#include <gtest/gtest.h>

namespace atlas::asset_bundles
{
namespace
{
/// @brief Fixture credential for the manifest.
constexpr asset_crypto::key_id project_key = 11;
/// @brief Independent fixture credential for the payload.
constexpr asset_crypto::key_id text_key = 12;
/// @brief Boundary shared by two compressible logical chunks.
constexpr std::size_t chunk_size = 4096;

/// @brief Owned fixture for a complete writer-to-streamer transaction.
struct encrypted_package : testing::Test
{
    /// @brief Fresh isolated directory for each scenario.
    streaming::tests::temporary_assets files;
    /// @brief Directory authorized for the mounted package.
    const std::filesystem::path root = files.path().parent_path();
    /// @brief Workers drained before temporary files are removed.
    jobs::job_system workers{2};
    /// @brief Stable authored project namespace.
    const assets::namespace_id space = assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23");
    /// @brief Persistent identity for the logical localization bytes.
    const assets::asset_ref locale{{space, 1}, assets::asset_type::localization};
    /// @brief Two compressed regions followed by a short tail.
    const std::string logical = std::string(chunk_size, 'a') + std::string(chunk_size, 'b') + "xyz";
    /// @brief Trusted authored catalog used by the package writer.
    const assets::catalog catalog = assets::catalog::compile(
        {space, 2, {{locale, {"content", "language.txt"}, 1, logical.size()}}});
    /// @brief Selected root for the fixture build.
    const std::array<assets::asset_ref, 1> roots{locale};
    /// @brief Borrowed authored input matching the catalog.
    const std::array<payload, 1> inputs{{{locale, 1, std::as_bytes(std::span(logical))}}};
    /// @brief Compression and explicit synthetic credential provisioning.
    options profile{
        .chunk_bytes = chunk_size,
        .codec = compression::zstd,
        .protection = {asset_crypto::suite::aes_256_gcm,
                       project_key,
                       {{assets::asset_type::localization, text_key}},
                       [](asset_crypto::key_id id) -> std::shared_ptr<const asset_crypto::secret>
                       {
                           if (id != project_key && id != text_key)
                           {
                               return {};
                           }

                           auto key = std::make_shared<asset_crypto::secret>();
                           key->bytes.front() = static_cast<std::byte>(id);
                           return key;
                       }}};

    /// @brief Pin runtime encryption policy and the authored namespace.
    [[nodiscard]] streaming::bundle_mount config() const
    {
        return {.directory = root,
                .manifest = "manifest.atlas",
                .keys = profile.protection.keys,
                .require_encryption = true,
                .expected_space = space};
    }

    /// @brief Run the production writer over the selected closure.
    [[nodiscard]] package build() const
    {
        auto candidate = write(catalog, roots, inputs, profile);
        EXPECT_TRUE(candidate.has_value());
        return candidate.has_value() ? std::move(*candidate.value_if()) : package{};
    }

    /// @brief Place the candidate's files inside the test directory.
    void publish(const package& data)
    {
        write_file("manifest.atlas", data.manifest);
        for (const auto& member : data.members)
        {
            write_file(member.name, member.bytes);
        }
    }

    /// @brief Write a complete candidate member or manifest.
    void write_file(std::string_view name, std::span<const std::byte> bytes)
    {
        std::ofstream file{root / name, std::ios::binary};
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(file);
    }
};

/// @brief Verify logical identity and a partial read spanning two authenticated chunks.
TEST_F(encrypted_package, decrypts_a_range_spanning_two_independent_compressed_chunks)
{
    const auto data = build();
    ASSERT_NE(data, build());
    EXPECT_EQ(data.manifest[24], std::byte{3});
    ASSERT_TRUE(validate(data, catalog, roots, inputs, profile).has_value());
    ASSERT_NO_FATAL_FAILURE(publish(data));

    streaming::catalog_streamer mount{workers, config()};
    EXPECT_EQ(mount.metadata(locale).byte_size, logical.size());
    mount
        .read({locale, chunk_size - 2, 4, 1},
              [](streaming::read_stamp, const streaming::read_result& result)
              {
                  const auto* bytes =
                      std::get_if<std::shared_ptr<const streaming::asset_bytes>>(&result);
                  ASSERT_NE(bytes, nullptr);
                  EXPECT_TRUE(std::ranges::equal(**bytes, std::string_view{"aabb"}));
              })
        .get();
    EXPECT_EQ(mount.statistics().bundle_temporary_bytes, 0U);
}

/// @brief Reject broken index authentication and captured extent mismatches.
TEST_F(encrypted_package, rejects_modified_manifest_and_truncated_member_before_publication)
{
    const auto data = build();
    auto damaged = data;
    damaged.manifest.back() ^= std::byte{1};
    ASSERT_NO_FATAL_FAILURE(publish(damaged));
    EXPECT_FALSE((streaming::catalog_streamer{workers, config()}).valid());

    damaged = data;
    damaged.members.front().bytes.pop_back();
    ASSERT_NO_FATAL_FAILURE(publish(damaged));
    EXPECT_FALSE((streaming::catalog_streamer{workers, config()}).valid());
}

/// @brief A valid manifest cannot authorize bytes opened with the wrong payload credential.
TEST_F(encrypted_package, rejects_unauthenticated_bytes_before_copying_to_the_reader)
{
    profile.codec = compression::none;
    ASSERT_NO_FATAL_FAILURE(publish(build()));
    auto settings = config();
    settings.keys = [keys = settings.keys](asset_crypto::key_id id)
    {
        return keys(id == text_key ? project_key : id);
    };
    streaming::catalog_streamer mount{workers, settings};
    const auto rejected =
        mount
            .read({locale, 0, 4, 1},
                  [](streaming::read_stamp, const streaming::read_result& result)
                  {
                      EXPECT_TRUE(std::holds_alternative<streaming::read_failure>(result));
                  })
            .wait();
    ASSERT_TRUE(rejected.delivered());
    EXPECT_EQ(rejected.failure, streaming::read_errc::invalid_data);
    EXPECT_EQ(mount.statistics().bundle_temporary_bytes, 0U);
    EXPECT_EQ(mount.statistics().resident_bytes, 0U);
}

/// @brief Discard private output on failures and release both reservation types.
TEST_F(encrypted_package, discards_a_range_when_the_second_chunk_is_damaged_or_cancelled)
{
    auto data = build();
    const auto word = [&](std::size_t offset)
    {
        std::size_t value = 0;
        for (std::size_t index = 0; index < 8; ++index)
        {
            value |= std::to_integer<std::size_t>(data.manifest.at(offset + index)) << (8 * index);
        }

        return value;
    };
    const auto chunk_table = word(144);
    const auto second_chunk_offset = word(chunk_table + 96 + 40);
    data.members.front().bytes.at(second_chunk_offset) ^= std::byte{1};
    ASSERT_NO_FATAL_FAILURE(publish(data));

    streaming::catalog_streamer mount{workers, config()};
    const auto reject = [](streaming::read_stamp, const streaming::read_result& result)
    {
        EXPECT_TRUE(std::holds_alternative<streaming::read_failure>(result));
    };
    const auto corrupt = mount.read({locale, chunk_size - 2, 4, 1}, reject).wait();
    ASSERT_TRUE(corrupt.delivered());
    ASSERT_TRUE(corrupt.failure);
    EXPECT_NE(*corrupt.failure, streaming::read_errc::cancelled);
    std::stop_source stop;
    stop.request_stop();
    const auto cancelled =
        mount.read({locale, 0, 16, 1}, reject, {.cancellation = stop.get_token()}).wait();
    EXPECT_TRUE(cancelled.delivered());
    EXPECT_EQ(cancelled.failure, streaming::read_errc::cancelled);
    const auto statistics = mount.statistics();
    EXPECT_EQ(statistics.bundle_temporary_bytes, 0U);
    EXPECT_EQ(statistics.resident_bytes, 0U);
}
} // namespace
} // namespace atlas::asset_bundles
