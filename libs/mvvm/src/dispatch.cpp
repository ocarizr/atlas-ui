/** @file @brief Iterative state publication and bounded serial observer dispatch. */
#include "runtime_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::mvvm
{
/// @brief Equality reads typed columns directly; text is compared without making an owned copy.
bool view_model::impl::matches(std::uint32_t field, const value& data) const
{
    const auto index = layout->offsets[field];
    switch (type_of(data))
    {
        case value_type::boolean:
            return (booleans[index] != 0) == std::get<bool>(data);
        case value_type::integer:
            return integers[index] == std::get<std::int64_t>(data);
        case value_type::number:
            return numbers[index] == std::get<double>(data);
        case value_type::text:
            return std::string_view{texts[index]} == std::get<std::string>(data);
    }

    return false;
}

/// @brief Column layout is fixed at schema compilation; no runtime field-name dispatch occurs.
bool view_model::impl::commit(std::uint32_t field, const value& data)
{
    const auto index = layout->offsets[field];
    switch (type_of(data))
    {
        case value_type::boolean:
            booleans[index] = std::get<bool>(data) ? 1 : 0;
            break;
        case value_type::integer:
            integers[index] = std::get<std::int64_t>(data);
            break;
        case value_type::number:
            numbers[index] = std::get<double>(data);
            break;
        case value_type::text:
        {
            const auto& text = std::get<std::string>(data);
            if (text.size() > texts[index].capacity() && !reserve_bytes(text.size() + 1))
            {
                return false;
            }

            texts[index] = text;
            break;
        }
    }

    return true;
}

/// @brief Retain each observer through self-unsubscription and report the first failed callback.
dispatch_result view_model::impl::deliver(const queued_command& command)
{
    bool failed = false;
    const auto none = std::numeric_limits<std::size_t>::max();
    for (auto i = buckets[bucket(command.kind, command.index)].head; i != none;
         i = listeners[i].next)
    {
        if (!listeners[i].listener)
        {
            continue;
        }

        if (stats.callbacks == limits.max_callbacks)
        {
            return dispatch_result::failure(failed ? dispatch_error::publication
                                                   : dispatch_error::callbacks);
        }

        auto listener = listeners[i].listener;
        ++stats.callbacks;
        diagnostics::operation_measurement scope{destinations, {"mvvm.callback", "mvvm.dispatch"}};
        if (!listener->on_notify({command.kind, command.index,
                                  std::span{arguments}.subspan(command.offset, command.count),
                                  stats.frame, command.collection.get()},
                                 *facade))
        {
            scope.fail();
            failed = true;
        }
    }

    return failed ? dispatch_result::failure(dispatch_error::publication)
                  : dispatch_result::success();
}

/// @brief Report rejection at the caller's explicit owner boundary.
bool view_model::flush()
{
    return try_flush().has_value();
}

/// @brief Preflight before entering the shared owner loop or consuming any pending demands.
dispatch_result view_model::try_flush() noexcept
{
    if (!impl_->owner() || impl_->flushing || impl_->admitting || !impl_->stats.frame ||
        impl_->stats.failed)
    {
        return dispatch_result::failure(dispatch_error::unavailable);
    }

    return drain();
}

/// @brief Preserve the committed prefix and retire the queue exactly once on failure.
dispatch_result view_model::drain()
{
    const detail::flag_guard guard{impl_->flushing};
    diagnostics::operation_measurement scope{impl_->destinations, {"mvvm.flush", "mvvm.cpu"}};
    ++impl_->segment;
    const auto finish = [&](bool failed)
    {
        impl_->stats.failed = failed;
        impl_->queue.clear();
        impl_->arguments.clear();
        ++impl_->segment;
        if (failed)
        {
            scope.fail();
            diagnostics::write(
                impl_->destinations, diagnostics::log_level::warning, "mvvm",
                "dispatch failed; explicit reset required; committed values retained");
        }
    };

    for (std::size_t i = 0; i < impl_->queue.size(); ++i)
    {
        const auto command = impl_->queue[i];
        ++impl_->segment;
        if (command.kind == notification_kind::changed)
        {
            auto& data = impl_->arguments[command.offset];
            if (!impl_->resolve(command, data))
            {
                finish(true);
                return dispatch_result::failure(dispatch_error::overflow);
            }

            if (impl_->matches(command.index, data))
            {
                continue;
            }

            if (!impl_->commit(command.index, data))
            {
                finish(true);
                return dispatch_result::failure(dispatch_error::publication);
            }
        }

        if (command.collection)
        {
            impl_->collections[command.index] = command.collection->after.data_;
        }

        auto delivered = impl_->deliver(command);
        if (!delivered.has_value())
        {
            finish(true);
            return delivered;
        }
    }

    finish(false);
    return dispatch_result::success();
}
} // namespace atlas::mvvm
