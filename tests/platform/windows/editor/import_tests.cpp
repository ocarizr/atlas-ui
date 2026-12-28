/** @file @brief Incremental import admission, recovery and source-generation contracts. */
#include "../../../../libs/platform/windows/editor/asset_acquisition.hpp"
#include "../../../../libs/platform/windows/editor/import_copy.hpp"
#include "asset_files.hpp"
#include "document_file.hpp"
#include "native_asset_test_support.hpp"

namespace atlas::editor::tests
{
namespace
{
constexpr std::size_t mib =
    std::size_t{1024} * 1024; ///< Bytes per mebibyte for source and buffer sizes.

/// @brief Include temporary entries when checking rollback and shutdown.
bool empty_directory(const std::filesystem::path& path)
{
    return std::filesystem::directory_iterator{path} == std::filesystem::directory_iterator{};
}

/// @brief The test oracle uses one whole string independently of import storage.
std::string digest(const std::string& data)
{
    return asset_source_hash({reinterpret_cast<const std::uint8_t*>(data.data()), data.size()});
}

/// @brief Exercise differently sized buffers with identical source bytes.
struct import_case
{
    std::size_t size;   ///< Source extent in bytes.
    std::size_t budget; ///< Maximum admitted buffer bytes.
};

/// @brief Measure each size and budget in isolated storage.
class import_size_test : public native_assets_test, public testing::WithParamInterface<import_case>
{
};

/// @brief End-to-end timing includes owner publication and excludes fixture setup and verification.
TEST_P(import_size_test, CopiesExactBytes)
{
    const auto [size, budget] = GetParam();
    std::string data(size, 'x');
    for (std::size_t i = 0; i < size; i += 4093)
    {
        data[i] = static_cast<char>(i % 251);
    }

    data.back() = 'z';
    std::ofstream{files.path(), std::ios::binary} << data;
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    asset_transfer request{files.path(), {"texture", "large.bin"}, assets::asset_type::texture};
    request.limits = {std::max(budget, mib), budget};
    using clock = std::chrono::steady_clock; ///< Monotonic owner latency measurements.
    const auto start = clock::now();
    ASSERT_TRUE(repository->begin(request));
    auto longest = clock::now() - start;
    while (repository->busy() && clock::now() - start < std::chrono::seconds{30})
    {
        const auto before = clock::now();
        repository->poll();
        longest = std::max(longest, clock::now() - before);
        std::this_thread::yield();
    }

    const auto elapsed = std::chrono::duration<double>(clock::now() - start).count();
    ASSERT_FALSE(repository->busy());
    const auto stats = repository->progress();
    EXPECT_EQ(stats.total, size);
    EXPECT_EQ(stats.completed, size);
    EXPECT_EQ(stats.buffers, (size - 1) / budget + 1);
    EXPECT_EQ(stats.peak_bytes, std::min(size, budget));
    RecordProperty("elapsed_us", std::to_string(elapsed * 1e6));
    RecordProperty("owner_max_us",
                   std::to_string(std::chrono::duration<double, std::micro>(longest).count()));
    RecordProperty("mib_per_second", std::to_string(static_cast<double>(size) / mib / elapsed));
    RecordProperty("peak_bytes", std::to_string(stats.peak_bytes));
    RecordProperty("buffers", std::to_string(stats.buffers));
    ASSERT_EQ(repository->snapshot().document().records.size(), 1U);
    const auto record = repository->snapshot().document().records.front();
    EXPECT_EQ(record.byte_size, data.size());
    EXPECT_EQ(record.source_hash, digest(data));
    std::ifstream copy{root / "texture/large.bin", std::ios::binary};
    EXPECT_TRUE((std::string{std::istreambuf_iterator<char>{copy}, {}} == data));
}

/// @brief Cover exact and partial ranges across three buffer budgets.
constexpr import_case cases[] = {{1, 1},
                                 {mib, mib},
                                 {mib, mib / 16},
                                 {16 * mib + 1, mib / 16},
                                 {16 * mib + 1, mib},
                                 {16 * mib + 1, 4 * mib}};
INSTANTIATE_TEST_SUITE_P(Ranges, import_size_test, testing::ValuesIn(cases));

/// @brief Preserve identity across a same-size edit, relink and reopen.
TEST_F(native_assets_test, RegistersRefreshesAndRelinksLargeMedia)
{
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    const auto path = root / "video/movie.bin";
    std::string data(17 * mib, 'a');
    std::ofstream{path, std::ios::binary} << data;
    asset_transfer request{{}, {"video", "movie.bin"}, assets::asset_type::video, {}, false};
    ASSERT_TRUE(repository->begin(request));
    ASSERT_TRUE(finish(*repository));
    const auto original = repository->snapshot().document().records.front();
    EXPECT_EQ(original.source_hash, digest(data));
    data.back() = 'b';
    std::ofstream{path, std::ios::binary} << data;
    request.asset = original.reference;
    ASSERT_TRUE(repository->begin(request));
    ASSERT_TRUE(finish(*repository));
    const auto refreshed = repository->snapshot().document().records.front();
    EXPECT_EQ(refreshed.revision, original.revision + 1);
    EXPECT_EQ(refreshed.source_hash, digest(data));
    std::filesystem::rename(path, files.path());
    request.source = files.path();
    request.copy = true;
    ASSERT_TRUE(repository->begin(request));
    ASSERT_TRUE(finish(*repository));
    repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    ASSERT_EQ(repository->snapshot().document().records.size(), 1U);
    const auto& saved = repository->snapshot().document().records.front();
    EXPECT_EQ(saved.reference, original.reference);
    EXPECT_EQ(saved.revision, refreshed.revision);
    EXPECT_EQ(saved.source_hash, refreshed.source_hash);
    EXPECT_EQ(std::filesystem::file_size(path), data.size());
}

/// @brief Verify that rejected inputs allocate no buffers and leave no files.
TEST_F(native_assets_test, RejectsEmptyMissingAndUnfundedSourcesBeforeCopy)
{
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    asset_transfer request{files.path(), {"audio", "empty.bin"}, assets::asset_type::audio};
    const auto reject = [&](inspection_issue expected)
    {
        inspection_issue issue{};
        ASSERT_TRUE(repository->begin(request));
        EXPECT_FALSE(finish(*repository, &issue));
        EXPECT_EQ(issue, expected);
        EXPECT_EQ(repository->progress().buffers, 0U);
        EXPECT_TRUE(empty_directory(root / request.target.root));
        EXPECT_TRUE(repository->snapshot().document().records.empty());
    };
    reject(inspection_issue::acquisition_failed);
    std::ofstream{files.path()}.close();
    reject(inspection_issue::acquisition_failed);
    files.write();
    request.limits.buffer_bytes = 0;
    reject(inspection_issue::budget_exhausted);
    request.limits = {1, 3};
    request.type = assets::asset_type::widget;
    request.target = {"widget", "large.xml"};
    reject(inspection_issue::budget_exhausted);
    std::filesystem::resize_file(files.path(), 16 * mib + 1);
    reject(inspection_issue::invalid_content);
}

/// @brief Protect a competing destination and drain a subsequent import on shutdown.
TEST_F(native_assets_test, LateDestinationCollisionAndShutdownDiscardPrivateBytes)
{
    files.write();
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    asset_transfer request{files.path(), {"audio", "copy.bin"}, assets::asset_type::audio};
    request.limits = {1, 1};
    ASSERT_TRUE(repository->begin(request));
    const auto path = root / "audio/copy.bin";
    std::ofstream{path} << "winner";
    inspection_issue issue{};
    EXPECT_FALSE(finish(*repository, &issue));
    EXPECT_EQ(issue, inspection_issue::write_failed);
    EXPECT_TRUE(repository->snapshot().document().records.empty());
    EXPECT_EQ(std::filesystem::file_size(path), 6U);
    std::filesystem::remove(path);
    ASSERT_TRUE(repository->begin(request));
    repository.reset();
    EXPECT_TRUE(empty_directory(root / "audio"));
}

/// @brief Reject a source truncated after the private copy was flushed.
TEST_F(native_assets_test, TruncationDuringOwnerValidationDiscardsFlushedCopy)
{
    files.write();
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    asset_transfer request{files.path(), {"shader", "test.hlsl"}, assets::asset_type::shader};
    request.validate_candidate = [&](auto)
    {
        std::filesystem::resize_file(files.path(), 1);
        return true;
    };
    ASSERT_TRUE(repository->begin(request));
    inspection_issue issue{};
    EXPECT_FALSE(finish(*repository, &issue));
    EXPECT_EQ(issue, inspection_issue::source_changed);
    EXPECT_TRUE(empty_directory(root / "shader"));
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief A new catalog generation invalidates a fully acquired source before publication.
TEST_F(native_assets_test, CancelDuringOwnerValidationDiscardsFlushedCopy)
{
    files.write();
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    asset_transfer request{files.path(), {"shader", "cancel.hlsl"}, assets::asset_type::shader};
    request.validate_candidate = [&](auto)
    {
        repository->cancel();
        return true;
    };
    ASSERT_TRUE(repository->begin(request));
    EXPECT_FALSE(finish(*repository));
    EXPECT_TRUE(empty_directory(root / "shader"));
    EXPECT_TRUE(repository->snapshot().document().records.empty());
}

/// @brief Reopen sees only the prior catalog on both sides of the source rename.
TEST_F(native_assets_test, ReopenIgnoresPartialAndUncommittedCopies)
{
    files.write();
    auto repository = open_asset_repository(root, workers, {});
    ASSERT_TRUE(repository);
    ASSERT_TRUE(repository->begin({files.path(), {"audio", "old.bin"}, assets::asset_type::audio}));
    ASSERT_TRUE(finish(*repository));
    const auto before = assets::write_xml(repository->snapshot());
    const auto target = root / "audio/new.bin";
    const auto reopen = [&]
    {
        const auto reopened = open_asset_repository(root, workers, {});
        ASSERT_TRUE(reopened);
        EXPECT_EQ(assets::write_xml(reopened->snapshot()), before);
        EXPECT_EQ(read_editor_source(root / "audio/old.bin", workers, {}), "ABCD");
    };
    {
        import_copy copy{target};
        constexpr std::array<std::uint8_t, 2> block{1, 2};
        ASSERT_TRUE(copy.append(block));
        EXPECT_FALSE(document_exists(target));
        reopen();
        ASSERT_TRUE(copy.append(block));
        ASSERT_TRUE(copy.flush());
        ASSERT_TRUE(copy.publish(target));
        reopen();
    }
    EXPECT_FALSE(document_exists(target));
    reopen();
}

/// @brief Check exact delivery and subtraction before advancing large offsets.
TEST(import_range_test, RejectsShortDeliveryAndNeverWrapsAtTheMaximumExtent)
{
    constexpr auto end = std::numeric_limits<std::uint64_t>::max();
    import_cursor cursor{end, std::uint64_t{1} << 32};
    EXPECT_EQ(cursor.next(32).offset, std::uint64_t{1} << 32);
    import_cursor tail{end, end - 3};
    const auto range = tail.next(32);
    EXPECT_EQ(range.size, 3U);
    EXPECT_FALSE(tail.advance(range.size, 2));
    EXPECT_FALSE(tail.advance(4, 4));
    EXPECT_TRUE(tail.advance(range.size, 3));
    EXPECT_EQ(tail.next(32).size, 0U);
    EXPECT_EQ(tail.next(32).offset, end);
}
} // namespace
} // namespace atlas::editor::tests
