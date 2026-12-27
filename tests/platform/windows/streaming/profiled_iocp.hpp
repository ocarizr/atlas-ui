/** @file @brief Owner-thread timing of calls made by the production IOCP backend. */
#pragma once
#include "iocp_api.hpp"
#include <chrono>
#include <type_traits>

namespace atlas::streaming::tests
{
/// @brief Monotonic clock shared by wall and adapter timings.
using study_clock = std::chrono::steady_clock;

/// @brief Cumulative elapsed time and call count for one native adapter operation.
struct call_profile
{
    study_clock::duration elapsed{}; ///< Total time in completed calls.
    std::size_t calls{};             ///< Number of completed calls.

    /// @brief Time one native call and preserve its return and exception behavior.
    template <class Call> auto measure(Call&& call) noexcept(noexcept(call()))
    {
        const auto start = study_clock::now();
        if constexpr (std::is_void_v<decltype(call())>)
        {
            call();
            record(start);
        }
        else
        {
            auto result = call();
            record(start);
            return result;
        }
    }

  private:
    /// @brief Accumulate the completed call on the I/O owner thread.
    void record(study_clock::time_point start) noexcept
    {
        elapsed += study_clock::now() - start;
        ++calls;
    }
};

/// @brief Instrument the production calls while leaving native ownership with the backend.
class profiled_iocp final : public detail::iocp_api
{
  public:
    /// @copydoc detail::iocp_api::create_port
    detail::handle_result create_port() override
    {
        return native_->create_port();
    }

    /// @copydoc detail::iocp_api::open_file
    detail::handle_result open_file(const asset_source& source) override
    {
        return open.measure(
            [&]
            {
                return native_->open_file(source);
            });
    }

    /// @copydoc detail::iocp_api::file_size
    detail::extent_result file_size(HANDLE file) override
    {
        return size.measure(
            [&]
            {
                return native_->file_size(file);
            });
    }

    /// @copydoc detail::iocp_api::associate
    DWORD associate(HANDLE file, HANDLE port) override
    {
        return association.measure(
            [&]
            {
                return native_->associate(file, port);
            });
    }

    /// @copydoc detail::iocp_api::read
    DWORD read(HANDLE file, std::span<std::uint8_t> bytes, OVERLAPPED& state) noexcept override
    {
        submitted_bytes += bytes.size();
        return submit.measure(
            [&]() noexcept
            {
                return native_->read(file, bytes, state);
            });
    }

    /// @copydoc detail::iocp_api::cancel
    DWORD cancel(HANDLE file, OVERLAPPED& state) noexcept override
    {
        return native_->cancel(file, state);
    }

    /// @copydoc detail::iocp_api::wait
    detail::completion_packet wait(HANDLE port, bool block) noexcept override
    {
        return dequeue.measure(
            [&]() noexcept
            {
                return native_->wait(port, block);
            });
    }

    /// @copydoc detail::iocp_api::finish
    void finish(HANDLE file, OVERLAPPED& state) noexcept override
    {
        native_->finish(file, state);
    }

    /// @copydoc detail::iocp_api::wake
    void wake(HANDLE port) noexcept override
    {
        native_->wake(port);
    }

    /// @copydoc detail::iocp_api::close
    void close(HANDLE handle) noexcept override
    {
        release.measure(
            [&]() noexcept
            {
                native_->close(handle);
            });
    }

    call_profile open, size, association, submit, dequeue, release; ///< Per-call measurements.
    std::size_t submitted_bytes{}; ///< Byte counts passed to the native ReadFile adapter.

  private:
    /// @brief System calls and their original error handling.
    std::shared_ptr<detail::iocp_api> native_{detail::make_windows_iocp_api()};
};
} // namespace atlas::streaming::tests
