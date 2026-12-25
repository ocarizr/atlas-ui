/** @file @brief Typed explicit-frame ingress between independent coordinator-owned domains. */
#include "domain_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::scripting
{
/// @brief Reject stale frame/sequence identities before changing ingress state or bytes.
message_result domain::enqueue(domain_message message) noexcept
{
    const auto* target = impl_->available() ? impl_->find(message.destination) : nullptr;
    if (!target || !target->enabled)
    {
        return message_result::failure(message_error::destination);
    }

    if (!impl_->frame || message.frame != impl_->frame)
    {
        return message_result::failure(message_error::frame);
    }

    if (message.sequence <= impl_->message_sequence)
    {
        return message_result::failure(message_error::sequence);
    }

    if (message.handler.empty() || message.handler.size() > 128 ||
        mvvm::invalid_text_byte(message.handler))
    {
        return message_result::failure(message_error::payload);
    }

    if (const auto error =
            detail::check_payload(32, message.arguments, impl_->limits.max_text_bytes))
    {
        return message_result::failure(*error == completion_error::capacity
                                           ? message_error::capacity
                                           : message_error::payload);
    }

    const auto bytes = message.handler.size() + detail::payload_bytes(message.arguments);
    if (impl_->messages.size() - impl_->message_head >= impl_->limits.max_pending_work ||
        bytes > impl_->limits.max_pending_bytes - impl_->message_bytes)
    {
        return message_result::failure(message_error::capacity);
    }

    if (impl_->message_head)
    {
        impl_->messages.erase(impl_->messages.begin(),
                              impl_->messages.begin() +
                                  static_cast<std::ptrdiff_t>(impl_->message_head));
        impl_->message_head = 0;
    }

    const auto sequence = message.sequence;
    impl_->messages.push_back(std::move(message));

    impl_->message_sequence = sequence;
    impl_->message_bytes += bytes;
    return message_result::success();
}

/// @brief Consume attempted events once; retirement after admission cannot target a new generation.
bool domain::deliver_messages()
{
    return try_deliver_messages().has_value();
}

/// @brief Expose the first failed delivery without replaying any attempted messages.
script_result<void> domain::try_deliver_messages() noexcept
{
    return detail::checked_operation<void>(
        [&](detail::failure_slot failure)
        {
            drain_messages(failure);
        });
}

/// @brief Consume attempted deliveries exactly once across retries.
void domain::drain_messages(detail::failure_slot failure)
{
    if (!valid())
    {
        detail::reject(failure, "unavailable domain");
        return;
    }

    const detail::busy_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"script.domain.messages", "script.dispatch"}};
    while (impl_->message_head < impl_->messages.size())
    {
        auto message = std::move(impl_->messages[impl_->message_head++]);
        impl_->message_bytes -= message.handler.size() + detail::payload_bytes(message.arguments);
        const auto found = std::find_if(impl_->entries.begin(), impl_->entries.end(),
                                        [&](const auto& entry)
                                        {
                                            return entry.identity == message.destination;
                                        });
        if (found == impl_->entries.end() || !found->enabled)
        {
            diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "scripting",
                               "discarded domain message for retired or disabled instance");
            continue;
        }

        found->behavior->impl_->call(message.handler, message.arguments, 0, {}, {}, failure);
        if (failure && *failure)
        {
            scope.fail();
            return;
        }
    }

    impl_->messages.clear();
    impl_->message_head = 0;
}
} // namespace atlas::scripting
