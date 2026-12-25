/** @file @brief Native worker completion transport and deterministic owner-phase acceptance. */
#include "session_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::scripting::detail
{
/// @brief Share UTF-8, scalar count and aggregate text validation across transport boundaries.
std::optional<completion_error> check_payload(std::uint8_t count,
                                              std::span<const mvvm::value> values,
                                              std::size_t max_text) noexcept
{
    if (values.size() > count)
    {
        return completion_error::payload;
    }

    std::size_t remaining = max_text;
    for (const auto& value : values)
    {
        if (const auto* text = std::get_if<std::string>(&value))
        {
            if (text->size() > remaining)
            {
                return completion_error::capacity;
            }

            if (mvvm::invalid_text_byte(*text))
            {
                return completion_error::payload;
            }

            remaining -= text->size();
        }

        if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
        {
            return completion_error::payload;
        }
    }

    return std::nullopt;
}

/// @brief Retire transport under lock, then notify stop callbacks without the lock.
void mailbox::close()
{
    {
        const std::lock_guard lock{mutex};
        closed = true;
        pending.clear();
        bytes = 0;
    }
    // Stop callbacks may synchronously attempt completion; never hold the transport lock here.
    cancellation.request_stop();
}
} // namespace atlas::scripting::detail

namespace atlas::scripting
{
/// @brief Copy validated values before single acceptance into a live generation mailbox.
result<bool, completion_error> work_request::try_complete(std::span<const mvvm::value> values,
                                                          bool success) const
{
    /// @brief Payload failure or a definitive acceptance decision.
    using completion = result<bool, completion_error>;
    const auto mail = destination_.lock();
    if (!mail || cancellation.stop_requested())
    {
        return completion::success(false);
    }

    if (const auto error = detail::check_payload(30, values, mail->max_text))
    {
        return completion::failure(*error);
    }

    std::vector<mvvm::value> result{values.begin(), values.end()};
    const std::lock_guard lock{mail->mutex};
    const auto found = std::find_if(mail->pending.begin(), mail->pending.end(),
                                    [&](const auto& entry)
                                    {
                                        return entry.id == ticket_;
                                    });
    if (mail->closed || found == mail->pending.end() || found->ready)
    {
        return completion::success(false);
    }

    const auto bytes = detail::payload_bytes(result);
    if (bytes > mail->limit - mail->bytes)
    {
        return completion::failure(completion_error::capacity);
    }

    mail->bytes += bytes;
    found->result = std::move(result);
    found->success = success;
    found->ready = true;
    return completion::success(true);
}

/// @brief Report only successful ticket consumption to callers without a retry policy.
bool work_request::complete(std::span<const mvvm::value> values, bool success) const
{
    const auto accepted = try_complete(values, success);
    return accepted.has_value() && *accepted.value_if();
}

/// @brief Move each unissued payload once without granting workers access to the VM.
script_result<std::vector<work_request>> session::try_take_requests()
{
    if (!valid() || !impl_->vm || impl_->stats.failed)
    {
        return script_result<std::vector<work_request>>::failure();
    }

    return script_result<std::vector<work_request>>::success(take_requests());
}

/// @brief Hand out each pending request once.
std::vector<work_request> session::take_requests()
{
    if (!valid())
    {
        return {};
    }

    if (!impl_->vm || impl_->stats.failed)
    {
        return {};
    }

    const detail::busy_guard guard{impl_->busy};
    const std::lock_guard lock{impl_->mail->mutex};
    std::vector<work_request> result;
    result.reserve(impl_->mail->pending.size());
    for (auto& pending : impl_->mail->pending)
    {
        if (pending.issued)
        {
            continue;
        }

        work_request work;
        work.id = pending.id;
        work.ticket_ = pending.id;
        impl_->mail->bytes -= pending.name.size() + detail::payload_bytes(pending.arguments);
        work.name = std::move(pending.name);
        work.arguments = std::move(pending.arguments);
        work.cancellation = impl_->mail->cancellation.get_token();
        work.destination_ = impl_->mail;
        result.push_back(std::move(work));
        pending.issued = true;
    }

    return result;
}

/// @brief Drain the ready submission-order prefix at an explicit serial boundary.
bool session::deliver_results()
{
    std::optional<script_failure> failure;
    drain_results(&failure);
    return !failure;
}

/// @brief Do not consume the failed ticket after a callback cancels its mailbox.
void session::drain_results(detail::failure_slot failure)
{
    if (!valid())
    {
        detail::reject(failure, "session unavailable");
        return;
    }

    if (!impl_->vm || impl_->stats.failed || !impl_->stats.frame)
    {
        detail::reject(failure, "native results need an admitted healthy script frame");
        return;
    }

    const auto mail = impl_->mail;
    const detail::busy_guard guard{impl_->delivering};
    std::size_t count = 0;
    {
        const std::lock_guard lock{mail->mutex};
        count = mail->pending.size();
    }
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"script.results", "script.dispatch"}};
    for (std::size_t i = 0; i < count; ++i)
    {
        std::vector<mvvm::value> arguments;
        std::uint64_t request_id = 0;
        {
            const std::lock_guard lock{mail->mutex};
            if (mail->pending.empty() || !mail->pending.front().ready)
            {
                break;
            }

            const auto& front = mail->pending.front();
            request_id = front.id;
            arguments.reserve(front.result.size() + 2);
            arguments.emplace_back(static_cast<std::int64_t>(front.id));
            arguments.emplace_back(front.success);
            arguments.insert(arguments.end(), front.result.begin(), front.result.end());
        }
        (void)impl_->call("on_result", arguments, request_id, {}, {}, failure);
        if (failure && *failure)
        {
            scope.fail();
            return;
        }

        const std::lock_guard lock{mail->mutex};
        mail->bytes -= detail::payload_bytes(mail->pending.front().result);
        mail->pending.erase(mail->pending.begin());
    }
}
} // namespace atlas::scripting
