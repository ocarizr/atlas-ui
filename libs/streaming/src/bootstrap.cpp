/** @file @brief Bounded startup metadata and shutdown trace I/O on coordinators. */
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <fstream>
#include <sstream>

namespace atlas::streaming
{
/// @brief Probe one byte beyond the caller's cap so a valid prefix never masks oversize input.
result<std::string, storage_errc> read_bootstrap(const std::filesystem::path& path,
                                                 std::size_t limit)
{
    using read = result<std::string, storage_errc>; ///< Owned metadata or the refusal reason.
    if (!jobs::is_coordinator_thread())
    {
        return read::failure(storage_errc::wrong_thread);
    }

    if (!limit || limit > std::size_t{64} * 1024)
    {
        return read::failure(storage_errc::invalid_limit);
    }

    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return read::failure(storage_errc::missing);
    }

    if (error)
    {
        return read::failure(storage_errc::io_error);
    }

    if (!std::filesystem::is_regular_file(status))
    {
        return read::failure(storage_errc::not_regular);
    }

    std::ifstream input{path, std::ios::binary};
    std::string bytes(limit + 1, '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (input.bad() || (input.fail() && !input.eof()))
    {
        return read::failure(storage_errc::io_error);
    }

    if (!input.eof())
    {
        return read::failure(storage_errc::too_large);
    }

    if (!input.gcount())
    {
        return read::failure(storage_errc::empty);
    }

    bytes.resize(static_cast<std::size_t>(input.gcount()));
    return read::success(std::move(bytes));
}

/// @brief Preflight before borrowing the mailbox, then join before reading it or leaving scope.
setup_read read_for_setup(asset_streamer& storage, read_request request)
{
    if (!jobs::is_coordinator_thread())
    {
        return setup_read::failure(read_errc::wrong_thread);
    }

    read_result acquired;
    auto ticket = storage.try_read(std::move(request),
                                   [&acquired](read_result result) noexcept
                                   {
                                       acquired = std::move(result);
                                   });
    if (!ticket.has_value())
    {
        return setup_read::failure(read_errc::rejected);
    }

    const auto outcome = ticket.value_if()->wait();
    if (!outcome.delivered())
    {
        return setup_read::failure(read_errc::internal_error);
    }

    if (const auto* error = std::get_if<read_failure>(&acquired))
    {
        return setup_read::failure(error->code);
    }

    return setup_read::success(std::get<std::shared_ptr<const asset_bytes>>(std::move(acquired)));
}

/// @brief Finish serialization before touching the selected destination.
result<void, storage_errc> export_profile(const std::filesystem::path& path,
                                          const diagnostics::profiler& profile,
                                          const std::stop_token& cancellation)
{
    using write = result<void, storage_errc>; ///< Acknowledgment after closing the output.
    if (!jobs::is_coordinator_thread())
    {
        return write::failure(storage_errc::wrong_thread);
    }

    if (cancellation.stop_requested())
    {
        return write::failure(storage_errc::cancelled);
    }

    std::ostringstream trace;
    if (!profile.write_chrome_trace(trace))
    {
        return write::failure(storage_errc::io_error);
    }

    if (cancellation.stop_requested())
    {
        return write::failure(storage_errc::cancelled);
    }

    std::ofstream output{path, std::ios::binary};
    output << trace.view();
    output.close();
    return output ? write::success() : write::failure(storage_errc::io_error);
}
} // namespace atlas::streaming
