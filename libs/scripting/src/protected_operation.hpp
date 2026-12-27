/** @file @brief Transitional containment for host operations outside Lua unwind frames. */
#pragma once
#include <atlas/scripting/session.hpp>

namespace atlas::scripting::detail
{
/// @brief Borrow the caller's error channel for the duration of a synchronous operation.
using failure_slot = std::optional<script_failure>*;

/// @brief Preserve the originating diagnostic if subsequent cleanup also fails.
inline void reject(failure_slot slot, std::string_view detail) noexcept
{
    if (slot && !*slot)
    {
        slot->emplace().describe(detail);
    }
}

/// @brief Return a value only after the entire operation has accepted it.
template <class T, class Operation> script_result<T> checked_operation(Operation operation) noexcept
{
    std::optional<script_failure> failure;
    if constexpr (std::is_void_v<T>)
    {
        operation(&failure);
        if (failure)
        {
            return script_result<void>::failure(*failure);
        }

        return script_result<void>::success();
    }
    else
    {
        auto value = operation(&failure);
        if (failure)
        {
            return script_result<T>::failure(*failure);
        }

        return script_result<T>::success(std::move(value));
    }
}
} // namespace atlas::scripting::detail
