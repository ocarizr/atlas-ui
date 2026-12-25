/** @file @brief Immutable signature validation reused by runtime and data-authored adapters. */
#include "schema_state.hpp"

namespace atlas::mvvm
{
namespace
{
/// @brief Reject invalid typed payloads without requiring a mutable runtime.
bool accepts_arguments(const signal_definition& signal, std::span<const value> args,
                       std::size_t max_text) noexcept
{
    if (args.size() != signal.parameters.size())
    {
        return false;
    }

    for (std::size_t i = 0; i < args.size(); ++i)
    {
        if (type_of(args[i]) != signal.parameters[i].type || detail::check_value(args[i], max_text))
        {
            return false;
        }
    }

    return true;
}

} // namespace

/// @brief Match only a valid action from this immutable generation.
bool schema::accepts(action_handle slot, std::span<const value> arguments) const noexcept
{
    return slot.schema == data_->id && slot.index < data_->source.actions.size() &&
           accepts_arguments(data_->source.actions[slot.index], arguments,
                             data_->limits.max_text_bytes);
}

/// @brief Match only a valid event from this immutable generation.
bool schema::accepts(event_handle slot, std::span<const value> arguments) const noexcept
{
    return slot.schema == data_->id && slot.index < data_->source.events.size() &&
           accepts_arguments(data_->source.events[slot.index], arguments,
                             data_->limits.max_text_bytes);
}

} // namespace atlas::mvvm
