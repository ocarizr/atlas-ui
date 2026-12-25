/** @file @brief Equivalent typed loose/range reads and coordinator publication checks. */
#include "temporary_assets.hpp"
#include <atlas/streaming/catalog_streamer.hpp>
#include <atomic>
#include <gtest/gtest.h>

namespace atlas::streaming::tests
{
namespace
{
/// @brief Build the same typed asset metadata for every backing layout.
assets::catalog example_catalog()
{
    assets::catalog_document draft{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23")};
    draft.records.push_back(
        {{assets::allocate_id(draft), assets::asset_type::ui}, {"ui", "menu.bin"}, 3, 4});
    return assets::catalog::compile(std::move(draft));
}

/// @brief Register a range within a shared backing product containing unrelated bytes.
storage_mount packed(const assets::catalog& catalog)
{
    auto bytes = std::make_shared<const asset_bytes>(asset_bytes{'X', 'A', 'B', 'C', 'D', 'Y'});
    return {{{"legacy_pack", memory_asset{std::move(bytes)}}},
            {{catalog.document().records.front().reference, 3, "legacy_pack", 1}}};
}
} // namespace

/// @brief An authored reference and asset-relative offset survive a storage-layout change.
TEST(typed_catalog_streaming, ResolvesEquivalentLooseAndPackRanges)
{
    temporary_assets files;
    files.write();
    jobs::job_system pool{2};
    const auto catalog = example_catalog();
    const auto reference = catalog.document().records.front().reference;
    const std::array roots{source_root{"ui", files.path().parent_path()}};
    auto loose_sources = prepare_loose_mount(catalog, roots);
    ASSERT_TRUE(loose_sources);
    catalog_streamer loose{pool, catalog, std::move(*loose_sources)};
    catalog_streamer package{pool, catalog, packed(catalog)};
    for (auto* mount : {&loose, &package})
    {
        EXPECT_EQ(mount->describe(reference).byte_size, 4U);
        mount
            ->read({reference, 1, 2, 3},
                   [mount](read_stamp stamp, const read_result& result)
                   {
                       ASSERT_TRUE(mount->accepts(stamp));
                       ASSERT_TRUE(
                           std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                       EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                                 (asset_bytes{'B', 'C'}));
                   })
            .get();
    }
}

/// @brief Replacement invalidates prepared reads and truncation preserves previously delivered
/// bytes.
TEST(typed_catalog_streaming, PreparedLooseGenerationRejectsReplacementAndTruncation)
{
    temporary_assets files;
    files.write();
    const auto modified = std::filesystem::file_time_type::clock::now();
    std::filesystem::last_write_time(files.path(), modified);
    jobs::job_system pool{1};
    const auto catalog = example_catalog();
    const auto reference = catalog.document().records.front().reference;
    const auto directory = files.path().parent_path();
    const std::array roots{source_root{"ui", directory}};
    auto prepared = prepare_loose_mount(catalog, roots);
    ASSERT_TRUE(prepared);
    const auto replacement = directory / "replacement.bin";
    std::ofstream{replacement, std::ios::binary} << "WXYZ";
    std::filesystem::last_write_time(replacement, modified);
    std::filesystem::rename(replacement, files.path());
    catalog_streamer previous{pool, catalog, std::move(*prepared)};
    auto draft = catalog.document();
    ++draft.records.front().revision;
    const auto updated = assets::catalog::compile(std::move(draft));
    auto current_sources = prepare_loose_mount(updated, roots);
    ASSERT_TRUE(current_sources);
    catalog_streamer current{pool, updated, std::move(*current_sources)};
    const auto expect_stale = [](const read_result& result)
    {
        ASSERT_TRUE(std::holds_alternative<read_failure>(result));
        EXPECT_EQ(std::get<read_failure>(result).code, read_errc::source_changed);
    };
    const auto stale = previous
                           .read({reference, 0, 1},
                                 [&](read_stamp stamp, const read_result& result)
                                 {
                                     EXPECT_FALSE(current.accepts(stamp));
                                     expect_stale(result);
                                 })
                           .wait();
    EXPECT_EQ(stale.failure, read_errc::source_changed);
    EXPECT_TRUE(stale.delivered());
    EXPECT_EQ(previous.statistics().resident_bytes, 0U);
    EXPECT_EQ(previous.statistics().failed, 1U);
    std::shared_ptr<const asset_bytes> retained;
    current
        .read({reference, 1, 2},
              [&](read_stamp stamp, read_result result)
              {
                  EXPECT_TRUE(current.accepts(stamp));
                  retained = std::get<std::shared_ptr<const asset_bytes>>(std::move(result));
              })
        .get();
    std::filesystem::resize_file(files.path(), 1);
    EXPECT_FALSE(prepare_loose_mount(updated, roots));
    current
        .read({reference, 0, 1},
              [&](read_stamp, const read_result& result)
              {
                  expect_stale(result);
              })
        .get();
    ASSERT_TRUE(retained);
    EXPECT_EQ(*retained, (asset_bytes{'X', 'Y'}));
}

/// @brief A ready result from the previous mount cannot publish after a same-revision replacement.
TEST(typed_catalog_streaming, RejectsStaleCompletionAtPublication)
{
    jobs::job_system pool{2};
    const auto catalog = example_catalog();
    const auto reference = catalog.document().records.front().reference;
    read_stamp previous_stamp;
    catalog_streamer previous{pool, catalog, packed(catalog)};
    auto ready = previous.read(
        {reference, 0, 4},
        [&](read_stamp stamp, const read_result& result)
        {
            EXPECT_TRUE(std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
            previous_stamp = stamp;
        });
    catalog_streamer current{pool, catalog, packed(catalog)};
    ready.get();
    EXPECT_TRUE(previous.accepts(previous_stamp));
    EXPECT_FALSE(current.accepts(previous_stamp));
    EXPECT_EQ(previous_stamp.revision, 3U);
}

/// @brief Validate routes atomically and reject reads crossing logical asset boundaries.
TEST(typed_catalog_streaming, RejectsIncompleteOrStaleMountAndInvalidRead)
{
    jobs::job_system pool{1};
    const auto catalog = example_catalog();
    const auto reference = catalog.document().records.front().reference;
    auto broken = packed(catalog);
    broken.routes.front().revision = 2;
    EXPECT_FALSE((catalog_streamer{pool, catalog, broken}).valid());
    broken.routes.front().revision = 3;
    broken.routes.front().offset = UINT64_MAX;
    EXPECT_FALSE((catalog_streamer{pool, catalog, broken}).valid());
    broken.routes.clear();
    EXPECT_FALSE((catalog_streamer{pool, catalog, broken}).valid());

    std::atomic_bool called{};
    const auto callback = [&](read_stamp, const read_result&)
    {
        called = true;
    };
    catalog_streamer mount{pool, catalog, packed(catalog)};
    const auto stale = mount.try_read({reference, 0, 1, 2}, callback);
    ASSERT_NE(stale.error_if(), nullptr);
    EXPECT_EQ(*stale.error_if(), admission_errc::stale_revision);
    const auto outside = mount.try_read({reference, 3, 2}, callback);
    ASSERT_NE(outside.error_if(), nullptr);
    EXPECT_EQ(*outside.error_if(), admission_errc::out_of_range);
    const auto wrong =
        mount.try_read({{reference.id, assets::asset_type::texture}, 0, 1}, callback);
    ASSERT_NE(wrong.error_if(), nullptr);
    EXPECT_EQ(*wrong.error_if(), admission_errc::type_mismatch);
    mount.shutdown();
    EXPECT_FALSE(called.load());
}

/// @brief Failed resolution and oversize requests never admit work or invoke the callback.
TEST(typed_catalog_streaming, RejectsInvalidFullReadsBeforeAdmission)
{
    jobs::job_system pool{1};
    const auto catalog = example_catalog();
    const auto reference = catalog.document().records.front().reference;
    catalog_streamer mount{pool, catalog, packed(catalog), {.max_read_bytes = 4}};
    catalog_streamer small{pool, catalog, packed(catalog), {.max_read_bytes = 3}};
    ASSERT_FALSE(small.accepts(mount.metadata(reference).stamp));
    EXPECT_EQ(small.metadata(reference).byte_size, 4U);
    const assets::asset_ref wrong_type{reference.id, assets::asset_type::texture};
    const assets::asset_ref missing{{reference.id.space, 2}, reference.type};
    std::atomic_bool called{};
    const auto callback = [&](read_stamp, const read_result&)
    {
        called = true;
    };
    const auto absent = mount.try_metadata(missing);
    ASSERT_NE(absent.error_if(), nullptr);
    EXPECT_EQ(absent.error_if()->code, assets::catalog_errc::missing);
    const auto incorrect = mount.try_metadata(wrong_type);
    ASSERT_NE(incorrect.error_if(), nullptr);
    EXPECT_EQ(incorrect.error_if()->code, assets::catalog_errc::type_mismatch);
    const auto refused = [](const read_admission& result, admission_errc expected)
    {
        ASSERT_NE(result.error_if(), nullptr);
        EXPECT_EQ(*result.error_if(), expected);
        EXPECT_EQ(result.value_if(), nullptr);
    };
    refused(mount.try_read_full({missing, 4}, callback), admission_errc::missing_asset);
    refused(mount.try_read_full({wrong_type, 4}, callback), admission_errc::type_mismatch);
    refused(mount.try_read_full({reference, 4, 2}, callback), admission_errc::stale_revision);
    refused(mount.try_read_full({reference, 4}, {}), admission_errc::missing_completion);
    refused(mount.try_read_full({reference, 3}, callback), admission_errc::read_limit);
    refused(small.try_read_full({reference, 4}, callback), admission_errc::read_limit);
    mount.shutdown();
    small.shutdown();
    EXPECT_EQ(mount.read_full({reference, 4}, callback).get().refusal, admission_errc::closed);
    EXPECT_FALSE(called.load());
    for (const auto* storage : {&mount, &small})
    {
        const auto counters = storage->statistics();
        EXPECT_EQ(counters.completed, 0U);
        EXPECT_EQ(counters.failed, 0U);
        EXPECT_EQ(counters.pending, 0U);
        EXPECT_EQ(counters.resident_bytes, 0U);
        EXPECT_EQ(counters.peak_resident_bytes, 0U);
    }
}

/// @brief Loose preparation fails before publication if the root or source is unavailable.
TEST(typed_catalog_streaming, RejectsUnauthorizedAndMissingLooseSources)
{
    temporary_assets files;
    const auto catalog = example_catalog();
    const std::array wrong{source_root{"textures", files.path().parent_path()}};
    EXPECT_FALSE(prepare_loose_mount(catalog, wrong));
    const std::array roots{source_root{"ui", files.path().parent_path()}};
    EXPECT_FALSE(prepare_loose_mount(catalog, roots));
    files.write();
    EXPECT_TRUE(prepare_loose_mount(catalog, roots));
}

/// @brief Persist and reopen an actual relink without changing the serialized reference.
TEST(typed_catalog_streaming, ReopensRenamedSourceWithTheSameReference)
{
    temporary_assets files;
    files.write();
    const auto old_catalog = example_catalog();
    auto draft = old_catalog.document();
    const auto reference = draft.records.front().reference;
    const auto root = files.path().parent_path();
    const std::array roots{source_root{"ui", root}};
    std::filesystem::rename(files.path(), root / "renamed.bin");
    EXPECT_FALSE(prepare_loose_mount(old_catalog, roots));
    draft.records.front().source.path = "renamed.bin";
    const auto reopened =
        assets::read_xml({assets::write_xml(assets::catalog::compile(draft)), "reopened.xml"});
    jobs::job_system pool{1};
    auto mount_sources = prepare_loose_mount(reopened, roots);
    ASSERT_TRUE(mount_sources);
    catalog_streamer mount{pool, reopened, std::move(*mount_sources)};
    mount
        .read({reference, 0, 4, 3},
              [](read_stamp, const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                  EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                            (asset_bytes{'A', 'B', 'C', 'D'}));
              })
        .get();
}

/// @brief Canonical containment rejects a valid locator redirected outside its root.
TEST(typed_catalog_streaming, RejectsLinkOutsideAuthorizedRoot)
{
    temporary_assets inside;
    temporary_assets outside;
    outside.write();
    std::error_code error;
    std::filesystem::create_symlink(outside.path(), inside.path(), error);
    if (error)
    {
        GTEST_SKIP() << "File symlink creation is unavailable: " << error.message();
    }

    const auto catalog = example_catalog();
    const std::array roots{source_root{"ui", inside.path().parent_path()}};
    EXPECT_FALSE(prepare_loose_mount(catalog, roots));
}

/// @brief The typed layer preserves legacy pre-cancellation and still returns an exact stamp.
TEST(typed_catalog_streaming, ForwardsCancellation)
{
    jobs::job_system pool{1};
    const auto catalog = example_catalog();
    const auto reference = catalog.document().records.front().reference;
    catalog_streamer mount{pool, catalog, packed(catalog)};
    std::stop_source cancellation;
    cancellation.request_stop();
    read_options options;
    options.cancellation = cancellation.get_token();
    mount
        .read(
            {reference, 0, 1},
            [&](read_stamp stamp, const read_result& result)
            {
                EXPECT_TRUE(mount.accepts(stamp));
                ASSERT_TRUE(std::holds_alternative<read_failure>(result));
                EXPECT_EQ(std::get<read_failure>(result).code, read_errc::cancelled);
            },
            options)
        .get();
}
} // namespace atlas::streaming::tests
