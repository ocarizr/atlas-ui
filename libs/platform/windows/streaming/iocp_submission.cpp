/** @file @brief Exception-safe native admission and exact-range chunk submission. */
#include "asset_reader.hpp"
#include "iocp_state.hpp"
#include <algorithm>

namespace atlas::streaming::detail
{
/// @brief Retain logical ownership before opening the native identity.
iocp_read::iocp_read(iocp_api& calls, std::shared_ptr<read_operation> work, HANDLE opened)
    : api{calls}, operation{std::move(work)}, file{opened}
{
}

/// @brief The backend guarantees that the kernel no longer references this request.
iocp_read::~iocp_read()
{
    api.close(file);
}

/// @brief Perform every potentially allocating step before calling ReadFile.
std::optional<acquisition> iocp_backend::start(const std::shared_ptr<read_operation>& operation,
                                               const asset_source& source)
{
    if (failure_)
    {
        return acquisition{*failure_};
    }

    if (operation->options.cancellation.stop_requested())
    {
        return acquisition{read_failure{read_errc::cancelled}};
    }

    const auto opened = api_->open_file(source);
    if (const auto* error = opened.error_if())
    {
        return acquisition{*error};
    }

    auto request = std::make_unique<iocp_read>(*api_, operation, *opened.value_if());
    const auto extent = api_->file_size(request->file);
    if (const auto* error = extent.error_if())
    {
        return acquisition{*error};
    }

    if (!valid_range(*extent.value_if(), operation->request))
    {
        return acquisition{read_failure{read_errc::out_of_range}};
    }

    operation->failure_code = read_errc::out_of_memory;
    request->output = allocate_buffer(operation->reservation, operation->request.size);
    if (!request->output)
    {
        return acquisition{read_failure{read_errc::out_of_memory}};
    }

    if (operation->options.cancellation.stop_requested())
    {
        return acquisition{read_failure{read_errc::cancelled}};
    }

    operation->failure_code = read_errc::io_error;
    if (operation->request.size == 0)
    {
        return acquisition{std::shared_ptr<const asset_bytes>{std::move(request->output)}};
    }

    const auto association = api_->associate(request->file, port_);
    if (association != ERROR_SUCCESS)
    {
        return acquisition{read_failure{read_errc::io_error, association}};
    }

    auto* identity = &request->native;
    auto [entry, inserted] = active_.emplace(identity, std::move(request));
    (void)inserted;
    const auto status = issue(*entry->second);
    if (status != ERROR_SUCCESS && status != ERROR_IO_PENDING)
    {
        active_.erase(entry);
        return acquisition{read_failure{read_errc::io_error, status}};
    }

    return std::nullopt;
}

/// @brief Reuse OVERLAPPED only after its previous packet was consumed.
DWORD iocp_backend::issue(iocp_read& request) noexcept
{
    request.native = {};
    const auto offset = request.operation->request.offset + request.progress;
    request.native.Offset = static_cast<DWORD>(offset);
    request.native.OffsetHigh = static_cast<DWORD>(offset >> 32);
    request.transfer = std::min(request.output->size() - request.progress, transfer_limit_);
    const auto status = api_->read(
        request.file, std::span{*request.output}.subspan(request.progress, request.transfer),
        request.native);
    request.pending = status == ERROR_SUCCESS || status == ERROR_IO_PENDING;
    return status;
}

/// @brief Cancellation is a request, never proof that native ownership ended.
void iocp_backend::cancel(iocp_read& request) noexcept
{
    if (request.cancellation_sent || !request.pending)
    {
        return;
    }

    request.cancellation_sent = true;
    ++cancellations_;
    const auto status = api_->cancel(request.file, request.native);
    if (status == ERROR_NOT_FOUND)
    {
        ++races_;
    }
    else if (status != ERROR_SUCCESS)
    {
        ++errors_;
    }
}
} // namespace atlas::streaming::detail
