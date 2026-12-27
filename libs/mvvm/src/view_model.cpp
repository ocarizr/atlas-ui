/** @file @brief Instance construction, typed direct reads and explicit frame/recovery lifecycle. */
#include "runtime_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::mvvm
{
/// @brief Reserve before dispatch; shared PMR owns numeric columns and transport metadata.
view_model::impl::impl(const schema& source, runtime_limits policy,
                       std::shared_ptr<std::pmr::memory_resource> resource,
                       diagnostics::services services)
    : description(source), layout(description.data_), limits(std::move(policy)),
      memory(std::move(resource)), collections(0, memory.get()), destinations(std::move(services)),
      booleans(0, memory.get()), integers(0, memory.get()), numbers(0, memory.get()),
      texts(0, memory.get()), queue(0, memory.get()), staged(0, memory.get()),
      arguments(0, memory.get()), latest(0, memory.get()), buckets(0, memory.get()),
      listeners(0, memory.get())
{
    if (!description.valid() || !instance || !limits.max_commands || limits.max_commands > 65536 ||
        !limits.max_arguments || limits.max_arguments > 1048576 || !limits.max_payload_bytes ||
        limits.max_payload_bytes > 16777216 || !limits.max_subscriptions ||
        limits.max_subscriptions > 65536 || !limits.max_callbacks ||
        limits.max_callbacks > 1048576 || limits.max_warning_details > 65536)
    {
        return;
    }

    const auto bucket_count = layout->source.fields.size() + layout->source.actions.size() +
                              layout->source.events.size() + layout->source.collections.size();
    if (!reserve_bytes(layout->counts[0] * sizeof(std::uint8_t)) ||
        !reserve_bytes(layout->counts[1] * sizeof(std::int64_t)) ||
        !reserve_bytes(layout->counts[2] * sizeof(double)) ||
        !reserve_bytes(layout->counts[3] * sizeof(std::pmr::string)) ||
        !reserve_bytes(std::min(layout->max_arguments, limits.max_arguments) * sizeof(value)) ||
        !reserve_bytes(limits.max_commands * sizeof(queued_command)) ||
        !reserve_bytes(limits.max_arguments * sizeof(value)) ||
        !reserve_bytes(bucket_count * sizeof(subscription_bucket)) ||
        !reserve_bytes(limits.max_subscriptions * sizeof(registration)) ||
        !reserve_bytes(layout->source.fields.size() * sizeof(pending_field)) ||
        !reserve_bytes(layout->source.collections.size() *
                       sizeof(std::shared_ptr<const detail::collection_data>)))
    {
        return;
    }

    booleans.resize(layout->counts[0]);
    integers.resize(layout->counts[1]);
    numbers.resize(layout->counts[2]);
    texts.reserve(layout->counts[3]);
    for (std::size_t i = 0; i < layout->counts[3]; ++i)
    {
        texts.emplace_back();
    }

    staged.reserve(std::min(layout->max_arguments, limits.max_arguments));
    queue.reserve(limits.max_commands);
    arguments.reserve(limits.max_arguments);
    buckets.resize(bucket_count);
    listeners.reserve(limits.max_subscriptions);
    latest.resize(layout->source.fields.size());
    if (!initialize_collections())
    {
        return;
    }

    for (std::size_t i = 0; i < layout->source.fields.size(); ++i)
    {
        if (!commit(static_cast<std::uint32_t>(i), layout->source.fields[i].initial))
        {
            return;
        }
    }

    valid = true;
}

/// @brief Only immutable thread identity is inspected before rejecting a foreign caller.
bool view_model::impl::owner() const
{
    return thread == std::this_thread::get_id() && valid;
}

/// @brief Demands require an admitted healthy frame and a nonreentrant producer.
bool view_model::impl::writable() const
{
    return owner() && !admitting && stats.frame && !stats.failed;
}

/// @brief Check the generation, type and range before indexing a typed column.
std::optional<std::uint32_t> view_model::impl::offset(field_handle slot, value_type type) const
{
    if (!owner() || description.type(slot) != type)
    {
        return std::nullopt;
    }

    return layout->offsets[slot.index];
}

/// @brief Runtime limits never silently weaken schema type or string validation.
view_model::view_model(const schema& description, runtime_limits limits,
                       std::shared_ptr<std::pmr::memory_resource> memory,
                       const diagnostics::services& destinations)
{
    diagnostics::operation_measurement scope{destinations, {"mvvm.create", "mvvm.cpu"}};
    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    impl_ = std::make_unique<impl>(description, std::move(limits), std::move(memory), destinations);
    impl_->facade = this;
    if (!valid())
    {
        scope.fail();
    }
}

/// @brief Destroying mutable state from a callback or foreign thread is a contract violation.
view_model::~view_model()
{
    if (impl_->thread != std::this_thread::get_id() || impl_->flushing || impl_->admitting)
    {
        std::terminate();
    }

    impl_->flushing = true;
    impl_->admitting = true;
}

/// @brief Metadata observations are safe on the owner during notifications.
const schema& view_model::description() const
{
    return impl_->description;
}

/// @brief Only fully admitted instances can mutate state.
bool view_model::valid() const noexcept
{
    return impl_->valid;
}

/// @brief Logical values use byte columns instead of shared bit proxies.
std::optional<bool> view_model::boolean(field_handle slot) const
{
    const auto index = impl_->offset(slot, value_type::boolean);
    if (!index)
    {
        return std::nullopt;
    }

    return impl_->booleans[*index] != 0;
}

/// @brief No name lookup or variant visitation occurs in this typed read.
std::optional<std::int64_t> view_model::integer(field_handle slot) const
{
    const auto index = impl_->offset(slot, value_type::integer);
    if (!index)
    {
        return std::nullopt;
    }

    return impl_->integers[*index];
}

/// @brief Numbers retain their authored double precision.
std::optional<double> view_model::number(field_handle slot) const
{
    const auto index = impl_->offset(slot, value_type::number);
    if (!index)
    {
        return std::nullopt;
    }

    return impl_->numbers[*index];
}

/// @brief Text views are borrowed across reads, not across commits to that field.
std::optional<std::string_view> view_model::text(field_handle slot) const
{
    const auto index = impl_->offset(slot, value_type::text);
    if (!index)
    {
        return std::nullopt;
    }

    return impl_->texts[*index];
}

/// @brief Generic values intentionally own their text boundary payload.
std::optional<value> view_model::impl::read(field_handle slot) const
{
    const auto type = description.type(slot);
    if (!owner() || !type)
    {
        return std::nullopt;
    }

    const auto index = layout->offsets[slot.index];
    switch (*type)
    {
        case value_type::boolean:
            return booleans[index] != 0;
        case value_type::integer:
            return integers[index];
        case value_type::number:
            return numbers[index];
        case value_type::text:
            return std::string{texts[index]};
    }

    return std::nullopt;
}

/// @brief Own the result rather than leaking mutable instance storage.
std::optional<value> view_model::read(field_handle slot) const
{
    return impl_->read(slot);
}

/// @brief Check ownership before reading field metadata or mutable data.
std::optional<value> view_model::try_read(std::string_view name) const noexcept
{
    if (impl_->thread != std::this_thread::get_id())
    {
        return std::nullopt;
    }

    if (const auto slot = impl_->description.find_field(name))
    {
        return impl_->read(*slot);
    }

    return std::nullopt;
}

/// @brief Failed or unfinished work must be explicitly resolved before a new frame.
bool view_model::begin_frame(std::uint64_t frame)
{
    return try_begin_frame(frame).has_value();
}

/// @brief Validate the next frame without consuming the existing queue on rejection.
dispatch_result view_model::try_begin_frame(std::uint64_t frame) noexcept
{
    if (!impl_->owner() || impl_->flushing || impl_->admitting || impl_->stats.failed ||
        !impl_->queue.empty())
    {
        return dispatch_result::failure(dispatch_error::unavailable);
    }

    if (!frame || frame <= impl_->stats.frame)
    {
        return dispatch_result::failure(dispatch_error::frame);
    }

    impl_->stats = {frame, 0, 0, 0, false};
    impl_->payload_bytes = impl_->admitted_arguments = 0;
    impl_->segment = 1;
    std::fill(impl_->latest.begin(), impl_->latest.end(), pending_field{});
    return dispatch_result::success();
}

/// @brief Recovery preserves committed values and registrations; client effects are not rolled
/// back.
bool view_model::reset()
{
    if (!impl_->owner() || impl_->flushing || impl_->admitting)
    {
        return false;
    }

    impl_->queue.clear();
    impl_->arguments.clear();
    impl_->stats.failed = false;
    ++impl_->segment;
    return true;
}

/// @brief Statistics are observed synchronously on the owner.
statistics view_model::inspect() const
{
    return impl_->owner() ? impl_->stats : statistics{.failed = true};
}
} // namespace atlas::mvvm
