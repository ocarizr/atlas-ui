/** @file @brief Independently framed compressed bundle reads, failure and resource accounting. */
#include "bundle_fixture.hpp"
#include "compressed_v1.hpp"
#include <algorithm>
#include <tuple>

namespace atlas::streaming::tests
{
namespace
{
constexpr std::size_t logical_size = 8195; ///< Two compressed chunks and a three-byte plain tail.
constexpr std::size_t chunk_table = 369;   ///< Offset in the frozen manifest.
constexpr std::size_t second_frame = 96;   ///< Physical extent of the second frame.
constexpr std::size_t encoded_size = 28;   ///< Base64 extent of each compressed frame.

/// @brief Independent wire checksum for mutations that must pass transport validation.
std::uint64_t hash(std::span<const std::uint8_t> first, std::span<const std::uint8_t> rest = {})
{
    std::uint64_t result = 14695981039346656037ULL;
    for (auto range : {first, rest})
    {
        for (auto byte : range)
        {
            result = (result ^ byte) * 1099511628211ULL;
        }
    }

    return result;
}

/// @brief Write a little-endian checksum or identity into the fixed fixture.
void set_word(std::span<std::uint8_t, 8> field, std::uint64_t value)
{
    for (auto& byte : field)
    {
        byte = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}

/// @brief Bind the mutated tables and member header to their new package identity.
void repair_checks(std::span<std::uint8_t> manifest, std::span<std::uint8_t> member)
{
    const auto identity = hash(manifest.subspan(32, 16), manifest.subspan(216));
    set_word(manifest.subspan<48, 8>(), identity);
    set_word(member.subspan<48, 8>(), identity);
    set_word(manifest.subspan<192, 8>(), hash(member.first(64)));
    set_word(manifest.subspan<160, 8>(), hash(manifest.first(160), manifest.subspan(168)));
}

/// @brief Isolated loose and bundle paths using the same authoritative asset identity.
struct compressed_bundle : testing::Test
{
    temporary_assets files;                                  ///< Private storage files.
    std::filesystem::path root = files.path().parent_path(); ///< Mount root.
    jobs::job_system pool{1};                                ///< All decode and delivery work.
    assets::asset_ref source = fixture_reference();          ///< Persistent logical asset.
    bundle_mount config{root, "manifest.bin"};               ///< Bundle manifest route.

    /// @brief Compare a range using the same logical API for every backing.
    void expect_range(catalog_streamer& mount, std::size_t offset, std::string_view expected)
    {
        mount
            .read({source, offset, expected.size(), 7},
                  [&](read_stamp stamp, const read_result& result)
                  {
                      EXPECT_EQ(stamp.reference, source);
                      ASSERT_TRUE(
                          std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                      const auto& bytes = *std::get<std::shared_ptr<const asset_bytes>>(result);
                      EXPECT_TRUE(std::ranges::equal(bytes, expected));
                  })
            .get();
    }
};

/// @brief Request cancellation when the decoder allocates its intermediate and output scratch.
class cancel_on_decode final : public std::pmr::memory_resource
{
  public:
    std::stop_source cancellation; ///< Signal retained throughout the read.

  private:
    /// @brief A 19-byte frame and 4096 logical bytes share one allocation in this fixture.
    void* do_allocate(std::size_t size, std::size_t alignment) override
    {
        if (size == 4115)
        {
            cancellation.request_stop();
        }

        return std::pmr::new_delete_resource()->allocate(size, alignment);
    }

    /// @brief Forward the original allocation's size and alignment.
    void do_deallocate(void* pointer, std::size_t size, std::size_t alignment) override
    {
        std::pmr::new_delete_resource()->deallocate(pointer, size, alignment);
    }

    /// @brief This allocator has per-test cancellation state.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};
} // namespace

/// @brief Full and partial reads include plain tails, EOF and empty assets.
TEST_F(compressed_bundle, preserves_loose_bytes_and_logical_identity)
{
    ASSERT_NO_FATAL_FAILURE(write_package(root, decode_fixture(compressed_v1)));
    const auto logical = std::string(4096, 'A') + std::string(4096, 'B') + "xyz";
    std::ofstream{files.path(), std::ios::binary} << logical;
    const auto catalog = assets::catalog::compile(
        {source.id.space, 2, {{source, {"source", "menu.bin"}, 7, logical.size()}}});
    const std::array roots{source_root{"source", root}};
    catalog_streamer loose{pool, catalog, prepare_loose_mount(catalog, roots)};
    catalog_streamer mounted{pool, config};
    for (auto* mount : {&loose, &mounted})
    {
        EXPECT_EQ(mount->metadata(source).byte_size, logical.size());
        expect_range(*mount, 0, logical);
        expect_range(*mount, 4093, "AAABBB");
        expect_range(*mount, 8189, "BBBxyz");
        expect_range(*mount, logical_size, "");
    }

    const assets::asset_ref empty{{source.id.space, 2}, assets::asset_type::texture};
    mounted
        .read_full({empty, 0},
                   [](read_stamp, const read_result& result)
                   {
                       EXPECT_TRUE(std::get<std::shared_ptr<const asset_bytes>>(result)->empty());
                   })
        .get();
    const auto stats = mounted.statistics();
    EXPECT_EQ(stats.bundle_temporary_bytes, 0U);
    EXPECT_EQ(stats.peak_bundle_temporary_bytes, 266291U);
    EXPECT_EQ(stats.peak_resident_bytes, logical_size);
}

/// @brief Cancellation during decode discards partial output and releases the whole reservation.
TEST_F(compressed_bundle, cancels_during_decode_and_reuses_temporary_budget)
{
    ASSERT_NO_FATAL_FAILURE(write_package(root, decode_fixture(compressed_v1)));
    const auto buffers = std::make_shared<cancel_on_decode>();
    catalog_streamer mounted{pool, config, {.max_bundle_temporary_bytes = 266291}, buffers};
    mounted
        .read({source, 4095, 2},
              [](read_stamp, const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<std::exception_ptr>(result));
                  EXPECT_THROW(std::rethrow_exception(std::get<std::exception_ptr>(result)),
                               jobs::job_cancelled);
              },
              {.cancellation = buffers->cancellation.get_token()})
        .get();
    EXPECT_EQ(mounted.statistics().bundle_temporary_bytes, 0U);
    EXPECT_EQ(mounted.statistics().resident_bytes, 0U);
    expect_range(mounted, 4095, "AB");
}

/// @brief Enforce the full decoder budget at mount, even for a one-byte logical read.
TEST_F(compressed_bundle, charges_decoder_and_releases_temporary_bytes_before_retention)
{
    ASSERT_NO_FATAL_FAILURE(write_package(root, decode_fixture(compressed_v1)));
    EXPECT_THROW((catalog_streamer{pool, config, {.max_bundle_temporary_bytes = 4096}}),
                 std::invalid_argument);
    std::shared_ptr<const asset_bytes> retained;
    catalog_streamer mounted{pool, config, {.max_resident_bytes = 1}};
    auto read =
        mounted.read({source, 4096, 1},
                     [&](read_stamp, read_result result)
                     {
                         retained = std::get<std::shared_ptr<const asset_bytes>>(std::move(result));
                     });
    mounted.shutdown();
    read.get();
    ASSERT_TRUE(retained);
    EXPECT_EQ(retained->front(), 'B');
    EXPECT_EQ(mounted.statistics().bundle_temporary_bytes, 0U);
    EXPECT_EQ(mounted.statistics().resident_bytes, 1U);
    retained.reset();
    EXPECT_EQ(mounted.statistics().resident_bytes, 0U);
}

/// @brief Unknown codec versions and false decoded extents cannot publish a mount.
TEST_F(compressed_bundle, rejects_unknown_codec_versions_and_unbounded_descriptors)
{
    for (auto offset : {chunk_table + 24, chunk_table + 68, chunk_table + 88})
    {
        auto package = decode_fixture(compressed_v1);
        package.front()[offset + 3] = 1;
        repair_checks(package.front(), package.back());
        ASSERT_NO_FATAL_FAILURE(write_package(root, package));
        EXPECT_THROW((catalog_streamer{pool, config}), std::invalid_argument);
    }
}

/// @brief A later malformed frame fails the whole request after available prefix bytes.
TEST_F(compressed_bundle, rejects_corruption_and_false_decoded_length_without_partial_success)
{
    for (const auto& [offset, replacement, repair] :
         {std::tuple{0U, 'A', false}, std::tuple{7U, 'B', true}, std::tuple{9U, '/', true}})
    {
        auto package = decode_fixture(compressed_v1);
        package.back()[second_frame + offset] = static_cast<std::uint8_t>(replacement);
        if (repair)
        {
            set_word(std::span(package.front()).subspan<chunk_table + 96 + 56, 8>(),
                     hash(std::span(package.back()).subspan(second_frame, encoded_size)));
            repair_checks(package.front(), package.back());
        }

        ASSERT_NO_FATAL_FAILURE(write_package(root, package));
        catalog_streamer mounted{pool, config};
        expect_range(mounted, 0, "A");
        mounted
            .read({source, 4095, 2},
                  [](read_stamp, const read_result& result)
                  {
                      ASSERT_TRUE(std::holds_alternative<std::exception_ptr>(result));
                      EXPECT_THROW(std::rethrow_exception(std::get<std::exception_ptr>(result)),
                                   std::invalid_argument);
                  })
            .get();
        EXPECT_EQ(mounted.statistics().resident_bytes, 0U);
        EXPECT_EQ(mounted.statistics().bundle_temporary_bytes, 0U);
    }
}
} // namespace atlas::streaming::tests
