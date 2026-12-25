/** @file @brief Bounded bootstrap input and coordinator-owned trace persistence. */
#include "temporary_assets.hpp"
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <gtest/gtest.h>
#include <sstream>

namespace atlas::streaming::tests
{
/// @brief Observe the error branch safely even when a regression returns success.
template <class Value>
void expect_error(const result<Value, storage_errc>& operation, storage_errc expected)
{
    ASSERT_NE(operation.error_if(), nullptr);
    EXPECT_EQ(*operation.error_if(), expected);
}

/// @brief One extra byte must invalidate an otherwise readable prefix.
TEST(bootstrap_storage, accepts_exact_limit_and_rejects_truncation)
{
    temporary_assets files;
    files.write();
    const auto bytes = read_bootstrap(files.path(), 4);
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(*bytes.value_if(), "ABCD");
    expect_error(read_bootstrap(files.path(), 3), storage_errc::too_large);
    expect_error(read_bootstrap(files.path(), 0), storage_errc::invalid_limit);
    expect_error(read_bootstrap(files.path(), 65537), storage_errc::invalid_limit);
}

/// @brief Preserve the distinction between absent, non-file and empty inputs.
TEST(bootstrap_storage, only_missing_files_are_optional)
{
    temporary_assets files;
    expect_error(read_bootstrap(files.path(), 8), storage_errc::missing);
    expect_error(read_bootstrap(files.path().parent_path(), 8), storage_errc::not_regular);
    std::ofstream{files.path()}.close();
    expect_error(read_bootstrap(files.path(), 8), storage_errc::empty);
}

/// @brief Refuse both operations before accessing the path from a worker.
TEST(bootstrap_storage, worker_cannot_read_or_truncate)
{
    temporary_assets files;
    files.write();
    diagnostics::profiler profile;
    jobs::job_system pool{1};
    const auto work = pool.submit(
        [&]
        {
            expect_error(read_bootstrap(files.path(), 4), storage_errc::wrong_thread);
            expect_error(export_profile(files.path(), profile), storage_errc::wrong_thread);
        });
    ASSERT_TRUE(pool.wait_result(work).has_value());
    const auto bytes = read_bootstrap(files.path(), 4);
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(*bytes.value_if(), "ABCD");
}

/// @brief A rejected coordinator join leaves no callback borrowing the caller's stack.
TEST(bootstrap_storage, registered_reads_preflight_before_admission_and_charge_retained_bytes)
{
    jobs::job_system pool{1};
    const auto source = std::make_shared<const asset_bytes>(asset_bytes{1, 2, 3});
    asset_streamer storage{pool, {{"input", memory_asset{source}}}};
    const auto job =
        pool.dispatcher().try_run("setup", &storage,
                                  [](jobs::job_context&, asset_streamer* target)
                                  {
                                      const auto result = read_for_setup(*target, {"input", 1, 2});
                                      ASSERT_NE(result.error_if(), nullptr);
                                      EXPECT_EQ(*result.error_if(), read_errc::wrong_thread);
                                  });
    EXPECT_TRUE(job.wait_result().has_value());
    EXPECT_EQ(storage.statistics().peak_resident_bytes, 0U);
    EXPECT_EQ(storage.statistics().completed, 0U);
    auto missing = read_for_setup(storage, {"missing", 0, 1});
    ASSERT_NE(missing.error_if(), nullptr);
    EXPECT_EQ(*missing.error_if(), read_errc::not_found);
    auto loaded = read_for_setup(storage, {"input", 1, 2});
    ASSERT_TRUE(loaded.has_value());
    auto bytes = std::move(*loaded.value_if());
    EXPECT_EQ(*bytes, (asset_bytes{2, 3}));
    EXPECT_EQ(storage.statistics().resident_bytes, 2U);
    bytes.reset();
    EXPECT_EQ(storage.statistics().resident_bytes, 0U);
}

/// @brief Check both failure paths without relying on operating system ACLs.
TEST(profile_export, cancellation_preserves_destination_and_unavailable_path_reports_failure)
{
    temporary_assets files;
    files.write();
    diagnostics::profiler profile;
    std::stop_source stop;
    stop.request_stop();
    expect_error(export_profile(files.path(), profile, stop.get_token()), storage_errc::cancelled);
    expect_error(export_profile(files.path() / "trace.json", profile), storage_errc::io_error);
    const auto bytes = read_bootstrap(files.path(), 4);
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(*bytes.value_if(), "ABCD");
}

/// @brief Compare all persisted bytes against the same completed capture.
TEST(profile_export, returns_only_after_the_complete_trace_is_readable)
{
    temporary_assets files;
    diagnostics::profiler profile;
    ASSERT_TRUE(profile.instant("snapshot", "test"));
    std::ostringstream expected;
    EXPECT_TRUE(profile.write_chrome_trace(expected));
    ASSERT_TRUE(export_profile(files.path(), profile).has_value());
    const auto bytes = read_bootstrap(files.path(), expected.str().size());
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(*bytes.value_if(), expected.str());
}
} // namespace atlas::streaming::tests
