/** @file @brief Exact typed reads of independently serialized bundle fixtures. */
#include "bundle_fixture.hpp"
#include <limits>

namespace atlas::streaming::tests
{
/// @brief The same range and ID resolve across loose, memory and multi-member bundle storage.
TEST(bundle_streaming, resolves_equivalent_ranges_across_members)
{
    temporary_assets files;
    const auto directory = files.path().parent_path();
    ASSERT_NO_FATAL_FAILURE(write_package(directory));
    const std::string_view logical = "Play\nSettings\nQuit\n";
    std::ofstream{files.path(), std::ios::binary} << logical;
    const auto reference = fixture_reference();
    const auto catalog = assets::catalog::compile(
        {reference.id.space, 2, {{reference, {"localization", "menu.bin"}, 7, logical.size()}}});
    const std::array roots{source_root{"localization", directory}};
    const auto bytes =
        std::make_shared<const asset_bytes>(asset_bytes(logical.begin(), logical.end()));
    jobs::job_system pool{1};
    catalog_streamer loose{pool, catalog, prepare_loose_mount(catalog, roots)};
    catalog_streamer memory{
        pool, catalog, {{{"source", memory_asset{bytes}}}, {{reference, 7, "source", 0}}}};
    catalog_streamer packaged{pool, bundle_mount{directory, "manifest.bin"}};
    for (auto* mount : {&loose, &memory, &packaged})
    {
        const auto metadata = mount->metadata(reference);
        EXPECT_EQ(metadata.byte_size, logical.size());
        EXPECT_EQ(metadata.stamp.reference, reference);
        EXPECT_EQ(metadata.stamp.revision, 7U);
        EXPECT_TRUE(mount->accepts(metadata.stamp));
        mount
            ->read_full({reference, logical.size(), 7},
                        [metadata, logical](read_stamp stamp, const read_result& result)
                        {
                            EXPECT_EQ(stamp.reference, metadata.stamp.reference);
                            EXPECT_EQ(stamp.revision, metadata.stamp.revision);
                            EXPECT_EQ(stamp.mount_generation, metadata.stamp.mount_generation);
                            ASSERT_TRUE(
                                std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                            EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                                      (asset_bytes{logical.begin(), logical.end()}));
                        })
            .get();
        mount
            ->read({reference, 7, 12, 7},
                   [mount, logical](read_stamp stamp, const read_result& result)
                   {
                       EXPECT_TRUE(mount->accepts(stamp));
                       ASSERT_TRUE(
                           std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                       const auto expected = logical.substr(7, 12);
                       EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                                 (asset_bytes{expected.begin(), expected.end()}));
                   })
            .get();
    }

    const assets::asset_ref empty{{reference.id.space, 3}, assets::asset_type::texture};
    EXPECT_FALSE(packaged.is_prepared(reference));
    EXPECT_EQ(packaged.describe(empty).byte_size, 0U);
    EXPECT_THROW((void)packaged.describe({{reference.id.space, 4}, reference.type}),
                 std::out_of_range);
    EXPECT_THROW((void)packaged.describe({reference.id, empty.type}), std::invalid_argument);
    const auto callback = [](read_stamp, const read_result&)
    {
        ADD_FAILURE() << "Invalid range dispatched";
    };
    EXPECT_THROW(packaged.read({reference, 18, 2}, callback), std::out_of_range);
    EXPECT_THROW(packaged.read({reference, std::numeric_limits<std::uint64_t>::max(), 0}, callback),
                 std::out_of_range);
    EXPECT_THROW(packaged.read({reference, 19, 0, 6}, callback), std::invalid_argument);
    std::filesystem::remove(directory / "bundle_2.bin");
    EXPECT_EQ(packaged.metadata(reference).byte_size, logical.size());
    packaged
        .read_full({empty, 0},
                   [](read_stamp, const read_result& result)
                   {
                       EXPECT_TRUE(std::get<std::shared_ptr<const asset_bytes>>(result)->empty());
                   })
        .get();
    for (const typed_read_request request : {typed_read_request{empty, 0, 0}, {reference, 19, 0}})
    {
        packaged
            .read(request,
                  [](read_stamp, const read_result& result)
                  {
                      ASSERT_TRUE(
                          std::holds_alternative<std::shared_ptr<const asset_bytes>>(result));
                      EXPECT_TRUE(std::get<std::shared_ptr<const asset_bytes>>(result)->empty());
                  })
            .get();
    }
}

/// @brief Touched chunks are verified in full and a later failure never publishes a prefix.
TEST(bundle_streaming, defers_payload_integrity_until_access)
{
    temporary_assets files;
    auto package = fixture_bytes();
    package[2].back() ^= 1;
    const auto directory = files.path().parent_path();
    ASSERT_NO_FATAL_FAILURE(write_package(directory, package));
    jobs::job_system pool{1};
    catalog_streamer mount{pool, bundle_mount{directory, "manifest.bin"}};
    const auto reference = fixture_reference();
    mount
        .read({reference, 0, 1},
              [](read_stamp, const read_result& result)
              {
                  EXPECT_EQ(*std::get<std::shared_ptr<const asset_bytes>>(result),
                            (asset_bytes{'P'}));
              })
        .get();
    mount
        .read({reference, 14, 3},
              [](read_stamp, const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<std::exception_ptr>(result));
                  EXPECT_THROW(std::rethrow_exception(std::get<std::exception_ptr>(result)),
                               std::invalid_argument);
              })
        .get();
}

/// @brief Shutdown drains a multi-member continuation, and its buffer survives the mount.
TEST(bundle_streaming, drains_accepted_chunks_and_preserves_retained_result)
{
    temporary_assets files;
    const auto directory = files.path().parent_path();
    ASSERT_NO_FATAL_FAILURE(write_package(directory));
    jobs::job_system pool{1};
    const auto reference = fixture_reference();
    std::shared_ptr<const asset_bytes> retained;
    read_stamp stamp{};
    {
        catalog_streamer mount{pool,
                               bundle_mount{directory, "manifest.bin"},
                               {.max_read_bytes = 19,
                                .max_pending_requests = 1,
                                .max_resident_bytes = 19,
                                .max_bundle_temporary_bytes = 16}};
        auto result = mount.read({reference, 0, 19},
                                 [&](read_stamp delivered, read_result bytes)
                                 {
                                     stamp = delivered;
                                     retained = std::get<std::shared_ptr<const asset_bytes>>(
                                         std::move(bytes));
                                 });
        mount.shutdown();
        result.get();
        EXPECT_FALSE(mount.accepts(stamp));
    }

    catalog_streamer replacement{pool, bundle_mount{directory, "manifest.bin"}};
    EXPECT_FALSE(replacement.accepts(stamp));
    ASSERT_TRUE(retained);
    EXPECT_EQ(std::string(retained->begin(), retained->end()), "Play\nSettings\nQuit\n");
}

namespace
{
/// @brief Trigger cancellation on the second stored transfer in this fixture.
class cancel_second_chunk final : public std::pmr::memory_resource
{
  public:
    std::stop_source cancellation; ///< Signal owned until the mounted read retires.

  private:
    /// @brief The second chunk has 12 encoded bytes and 4 preceding padding bytes.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        if (bytes == 16)
        {
            cancellation.request_stop();
        }

        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    /// @brief Forward the original allocation to its matching resource.
    void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override
    {
        std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
    }

    /// @brief This hook has per-test cancellation state.
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};
} // namespace

/// @brief A cancelled continuation releases the logical and temporary reservations exactly once.
TEST(bundle_streaming, cancels_between_chunks_and_reuses_admission)
{
    temporary_assets files;
    const auto directory = files.path().parent_path();
    ASSERT_NO_FATAL_FAILURE(write_package(directory));
    jobs::job_system pool{1};
    const auto buffers = std::make_shared<cancel_second_chunk>();
    catalog_streamer mount{pool,
                           bundle_mount{directory, "manifest.bin"},
                           {.max_resident_bytes = 19, .max_bundle_temporary_bytes = 16},
                           buffers};
    const auto reference = fixture_reference();
    mount
        .read_full({reference, 19},
                   [](read_stamp, const read_result& result)
                   {
                       ASSERT_TRUE(std::holds_alternative<std::exception_ptr>(result));
                       EXPECT_THROW(std::rethrow_exception(std::get<std::exception_ptr>(result)),
                                    jobs::job_cancelled);
                   },
                   {.cancellation = buffers->cancellation.get_token()})
        .get();
    ASSERT_TRUE(buffers->cancellation.stop_requested());
    mount
        .read_full({reference, 19},
                   [](read_stamp, const read_result& result)
                   {
                       EXPECT_EQ(std::get<std::shared_ptr<const asset_bytes>>(result)->size(), 19U);
                   })
        .get();
}

/// @brief A mounted file generation is rechecked on the path that supplies the bytes.
TEST(bundle_streaming, rejects_truncated_member_after_mount)
{
    temporary_assets files;
    const auto directory = files.path().parent_path();
    ASSERT_NO_FATAL_FAILURE(write_package(directory));
    jobs::job_system pool{1};
    catalog_streamer mount{pool, bundle_mount{directory, "manifest.bin"}};
    std::filesystem::resize_file(directory / "bundle_2.bin", 64);
    mount
        .read({fixture_reference(), 14, 5},
              [](read_stamp, const read_result& result)
              {
                  ASSERT_TRUE(std::holds_alternative<std::exception_ptr>(result));
                  EXPECT_THROW(std::rethrow_exception(std::get<std::exception_ptr>(result)),
                               source_changed);
              })
        .get();
}
} // namespace atlas::streaming::tests
