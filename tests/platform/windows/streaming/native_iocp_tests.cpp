/** @file @brief Actual Windows cancellation adapter exercised without depending on disk speed. */
#include "../../../streaming/temporary_assets.hpp"
#include "controlled_iocp.hpp"
#include <chrono>

namespace atlas::streaming::tests
{
namespace
{
/// @brief Check write sharing without changing the fixture's bytes or metadata.
DWORD probe_writer(const std::filesystem::path& path)
{
    const auto writer = CreateFileW(path.c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (writer == INVALID_HANDLE_VALUE)
    {
        return GetLastError();
    }

    CloseHandle(writer);
    return ERROR_SUCCESS;
}

/// @brief Drive the real completion queue with a diagnostic timeout.
std::optional<detail::file_completion> wait_for_read(detail::file_io& backend)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    std::optional<detail::file_completion> done;
    do
    {
        done = backend.poll(true);
    } while (!done && std::chrono::steady_clock::now() < deadline);

    return done;
}
} // namespace

/// @brief Stop after OS admission but before polling, so CancelIoEx is always attempted.
TEST_F(iocp_test, native_cancel_drains_actual_overlapped_read_even_when_completion_wins)
{
    temporary_assets assets;
    assets.write();
    const auto native = detail::make_file_io();
    std::stop_source stop;
    ASSERT_FALSE(native->start(operation(4, stop.get_token()), loose_file_asset{assets.path()}));
    stop.request_stop();
    auto done = wait_for_read(*native);
    ASSERT_TRUE(done);
    expect_cancelled(require_result(std::move(done)));
    EXPECT_EQ(native->statistics().cancellation_requests, 1);
    EXPECT_EQ(native->statistics().cancellation_errors, 0);
    EXPECT_FALSE(native->poll(false));
}

/// @brief A cancelled versioned read excludes writers only until its terminal packet is drained.
TEST_F(iocp_test, versioned_read_releases_writer_exclusion_at_cancelled_completion)
{
    temporary_assets assets;
    assets.write();
    const auto path = assets.path();
    const asset_source source = file_snapshot{path};
    ASSERT_EQ(probe_writer(path), ERROR_SUCCESS);

    // The backend drains before the temporary file is removed, even on a failed assertion.
    const auto native = detail::make_file_io();
    std::stop_source stop;
    ASSERT_FALSE(native->start(operation(4, stop.get_token()), source));
    EXPECT_EQ(probe_writer(path), ERROR_SHARING_VIOLATION);
    stop.request_stop();

    auto done = wait_for_read(*native);
    ASSERT_TRUE(done);
    expect_cancelled(require_result(std::move(done)));
    EXPECT_EQ(probe_writer(path), ERROR_SUCCESS);
    EXPECT_FALSE(native->poll(false));
}
} // namespace atlas::streaming::tests
