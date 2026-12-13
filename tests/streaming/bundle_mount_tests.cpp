/** @file @brief Manifest rejection and mount transaction coverage for plain bundles. */
#include "bundle_fixture.hpp"
#include <limits>

namespace atlas::streaming::tests
{
namespace
{
/// @brief One damaged field in the frozen wire fixture and its intended rejection.
struct mutation
{
    const char* name;       ///< Stable parameterized case name.
    std::size_t offset;     ///< Byte offset in the manifest.
    std::size_t width;      ///< Little-endian field width.
    std::uint64_t value;    ///< Replacement field value.
    bool update_checks;     ///< Rehash when targeting checks after integrity validation.
    const char* diagnostic; ///< Expected failure stage.
};

/// @brief Modify one numeric wire field without relying on the production serializer.
void set_field(std::span<std::uint8_t> field, std::uint64_t value)
{
    for (auto& byte : field)
    {
        byte = static_cast<std::uint8_t>(value & 255U);
        value >>= 8;
    }
}

/// @brief Repair metadata checks so the candidate proceeds to the mutated semantic invariant.
void repair_checks(std::span<std::uint8_t> bytes)
{
    const auto hash = [](std::span<const std::uint8_t> first, std::span<const std::uint8_t> second)
    {
        std::uint64_t result = 14695981039346656037ULL;
        for (const auto range : {first, second})
        {
            for (const auto byte : range)
            {
                result = (result ^ byte) * 1099511628211ULL;
            }
        }

        return result;
    };
    set_field(bytes.subspan(48, 8), hash(bytes.subspan(32, 16), bytes.subspan(312)));
    set_field(bytes.subspan(160, 8), hash(bytes.first(160), bytes.subspan(168)));
}

/// @brief Each case mutates and mounts its own copy.
using invalid_manifest = testing::TestWithParam<mutation>;

/// @brief Field offsets come from the fixed compatibility package, not runtime parsing.
constexpr std::array invalid_fields{
    mutation{"version", 4, 2, 2, false, "format version"},
    mutation{"unbounded_count", 64, 8, UINT64_MAX, false, "table extent or count"},
    mutation{"overlapping_table", 96, 8, 168, false, "table extent or count"},
    mutation{"integrity", 160, 8, 0, false, "manifest integrity"},
    mutation{"duplicate_id", 391, 8, 1, true, "Duplicate or invalid bundle asset ID"},
    mutation{"unsupported_schema", 363, 4, 2, true, "payload representation or schema"},
    mutation{"missing_link_target", 546, 8, 99, true, "typed bundle link target"},
    mutation{"invalid_link_type", 546, 8, 3, true, "typed bundle link target"},
    mutation{"logical_overflow", 606, 8, UINT64_MAX, true, "chunk lengths"},
    mutation{"physical_overflow", 622, 8, UINT64_MAX, true, "physical bundle extent"},
    mutation{"unsupported_transform", 646, 8, 1, true, "chunk transform"},
};
} // namespace

/// @brief Reject the malformed value at its intended validation stage.
TEST_P(invalid_manifest, rejects_damaged_metadata)
{
    temporary_assets files;
    const auto root = files.path().parent_path();
    auto package = fixture_bytes();
    const auto& change = GetParam();
    set_field(std::span{package.front()}.subspan(change.offset, change.width), change.value);
    if (change.update_checks)
    {
        repair_checks(package.front());
    }

    ASSERT_NO_FATAL_FAILURE(write_package(root, package));
    jobs::job_system pool{1};
    try
    {
        catalog_streamer mount{pool, bundle_mount{root, "manifest.bin"}};
        ADD_FAILURE() << "Damaged manifest mounted";
    }
    catch (const std::invalid_argument& error)
    {
        EXPECT_NE(std::string_view{error.what()}.find(change.diagnostic), std::string_view::npos)
            << error.what();
    }
}

INSTANTIATE_TEST_SUITE_P(plain_bundle, invalid_manifest, testing::ValuesIn(invalid_fields),
                         [](const auto& input)
                         {
                             return input.param.name;
                         });

/// @brief Mounting with a limit or missing member fails before replacing a working owner.
TEST(bundle_mounting, refuses_oversized_and_incomplete_candidates)
{
    temporary_assets files;
    const auto root = files.path().parent_path();
    ASSERT_NO_FATAL_FAILURE(write_package(root));
    jobs::job_system pool{1};
    const bundle_mount config{root, "manifest.bin"};
    catalog_streamer current{pool, config};
    const auto stamp = current.stamp(fixture_reference());
    const auto manifest_size = fixture_bytes().front().size();
    EXPECT_THROW((catalog_streamer{pool, bundle_mount{root, "manifest.bin", manifest_size - 1}}),
                 std::invalid_argument);
    EXPECT_THROW((catalog_streamer{pool, config, {.max_bundle_temporary_bytes = 15}}),
                 std::invalid_argument);
    EXPECT_THROW((catalog_streamer{pool, bundle_mount{root, "../manifest.bin"}}),
                 std::invalid_argument);
    std::filesystem::remove(root / "bundle_3.bin");
    EXPECT_THROW((catalog_streamer{pool, config}), std::invalid_argument);
    EXPECT_TRUE(current.accepts(stamp));
    current
        .read({fixture_reference(), 18, 1},
              [](read_stamp, const read_result& result)
              {
                  EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                            (asset_bytes{'\n'}));
              })
        .get();
}

/// @brief A member with the expected size still needs the correct header and package binding.
TEST(bundle_mounting, rejects_invalid_member_header)
{
    temporary_assets files;
    const auto root = files.path().parent_path();
    auto package = fixture_bytes();
    package[2][48] ^= 1;
    ASSERT_NO_FATAL_FAILURE(write_package(root, package));
    jobs::job_system pool{1};
    EXPECT_THROW((catalog_streamer{pool, bundle_mount{root, "manifest.bin"}}),
                 std::invalid_argument);
}
} // namespace atlas::streaming::tests
