/** @file @brief Ordered numeric deltas avoid stale read/modify/write across independent actions. */
#include "runtime_state.hpp"
#include <cmath>
#include <limits>

namespace atlas::mvvm
{
/// @brief Preserve every integer demand and check overflow against committed state at dispatch.
bool view_model::add_integer(field_handle slot, std::int64_t delta)
{
    if (!impl_->writable() || !impl_->offset(slot, value_type::integer))
    {
        return false;
    }

    value argument{delta};
    return impl_->enqueue(notification_kind::changed, slot.index, std::span{&argument, 1},
                          &argument, mutation_kind::add_integer);
}

/// @brief Floating deltas remain finite and are never coalesced as absolute replacements.
bool view_model::add_number(field_handle slot, double delta)
{
    if (!impl_->writable() || !impl_->offset(slot, value_type::number))
    {
        return false;
    }

    value argument{delta};
    if (detail::check_value(argument, impl_->layout->limits.max_text_bytes))
    {
        return false;
    }

    return impl_->enqueue(notification_kind::changed, slot.index, std::span{&argument, 1},
                          &argument, mutation_kind::add_number);
}

/// @brief Notifications receive the new committed candidate rather than its relative demand.
bool view_model::impl::resolve(const queued_command& command, value& argument) const
{
    if (command.mutation == mutation_kind::add_integer)
    {
        const auto current = integers[layout->offsets[command.index]];
        const auto delta = std::get<std::int64_t>(argument);
        if ((delta > 0 && current > std::numeric_limits<std::int64_t>::max() - delta) ||
            (delta < 0 && current < std::numeric_limits<std::int64_t>::min() - delta))
        {
            return false;
        }

        argument = current + delta;
    }
    else if (command.mutation == mutation_kind::add_number)
    {
        const auto result = numbers[layout->offsets[command.index]] + std::get<double>(argument);
        if (!std::isfinite(result))
        {
            return false;
        }

        argument = result;
    }

    return true;
}
} // namespace atlas::mvvm
