/** @file @brief Independently framed compressed bundle reads, failure and resource accounting. */
#include "bundle_fixture.hpp"
#include "compressed_v1.hpp"
#include <algorithm>
#include <semaphore>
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
class cancel_on_decode final
{
  public:
    std::stop_source cancellation; ///< Signal retained throughout the read.

  public:
    /// @brief A 19-byte frame and 4096 logical bytes share one allocation in this fixture.
    void* try_acquire(std::size_t size, std::size_t alignment) noexcept
    {
        if (size == 4115)
        {
            cancellation.request_stop();
        }

        return ::operator new(size, std::align_val_t{alignment}, std::nothrow);
    }

    /// @brief Forward the original allocation's size and alignment.
    void release(void* pointer, std::size_t bytes, std::size_t alignment) noexcept
    {
        ::operator delete(pointer, bytes, std::align_val_t{alignment});
    }
};
} // namespace

/// @brief A refused temporary reservation returns the resident charge without publishing a
/// callback.
TEST_F(compressed_bundle, rejects_second_decode_until_the_first_releases_its_scratch)
{
    ASSERT_NO_FATAL_FAILURE(write_package(root, decode_fixture(compressed_v1)));
    std::atomic<unsigned> callbacks{0};
    catalog_streamer mounted{
        pool, config, {.max_resident_bytes = 2, .max_bundle_temporary_bytes = 266291}};
    const auto gate = std::make_shared<std::binary_semaphore>(0);
    const auto blocked = pool.dispatcher().try_run(
        "hold decoder", gate,
        [](jobs::job_context&, const auto& permit)
        {
            EXPECT_TRUE(permit->try_acquire_for(std::chrono::seconds{10}));
        });
    ASSERT_TRUE(blocked.admission().has_value());
    const auto observe = [&callbacks](read_stamp, const read_result& result) noexcept
    {
        EXPECT_TRUE(std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
        ++callbacks;
    };
    auto first = mounted.try_read({source, 0, 1}, observe);
    const auto held = mounted.statistics().bundle_temporary_bytes;
    auto second = mounted.try_read({source, 4096, 1}, observe);
    const auto during = mounted.statistics();
    gate->release();
    ASSERT_TRUE(blocked.wait_result().has_value());
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first.value_if()->wait().delivered());
    ASSERT_NE(second.error_if(), nullptr);
    EXPECT_EQ(*second.error_if(), admission_errc::temporary_limit);
    EXPECT_EQ(during.resident_bytes, 1U);
    EXPECT_GT(held, 0U);
    EXPECT_EQ(during.bundle_temporary_bytes, held);
    EXPECT_EQ(callbacks.load(), 1U);
    EXPECT_EQ(mounted.statistics().resident_bytes, 0U);
    EXPECT_EQ(mounted.statistics().bundle_temporary_bytes, 0U);
    expect_range(mounted, 4096, "B");
}

/// @brief Full and partial reads include plain tails, EOF and empty assets.
TEST_F(compressed_bundle, preserves_loose_bytes_and_logical_identity)
{
    ASSERT_NO_FATAL_FAILURE(write_package(root, decode_fixture(compressed_v1)));
    const auto logical = std::string(4096, 'A') + std::string(4096, 'B') + "xyz";
    std::ofstream{files.path(), std::ios::binary} << logical;
    const auto catalog = assets::catalog::compile(
        {source.id.space, 2, {{source, {"source", "menu.bin"}, 7, logical.size()}}});
    const std::array roots{source_root{"source", root}};
    auto loose_sources = prepare_loose_mount(catalog, roots);
    ASSERT_TRUE(loose_sources);
    catalog_streamer loose{pool, catalog, std::move(*loose_sources)};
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
                  ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                  EXPECT_EQ(std::get<read_failure>(result).code, read_errc::cancelled);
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
    EXPECT_FALSE((catalog_streamer{pool, config, {.max_bundle_temporary_bytes = 4096}}).valid());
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
        EXPECT_FALSE((catalog_streamer{pool, config}).valid());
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
                      ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                      EXPECT_EQ(std::get<read_failure>(result).code, read_errc::invalid_data);
                  })
            .get();
        EXPECT_EQ(mounted.statistics().resident_bytes, 0U);
        EXPECT_EQ(mounted.statistics().bundle_temporary_bytes, 0U);
    }
}
} // namespace atlas::streaming::tests
