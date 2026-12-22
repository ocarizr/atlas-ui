/** @file @brief Transitional containment for host operations outside Lua unwind frames. */
#pragma once
#include <atlas/scripting/session.hpp>

namespace atlas::scripting::detail
{
/// @brief Catch only host code or complete protected operations, never raw Lua API calls.
bool contain_host(void (*operation)(void*), void* context) noexcept;

/// @brief Borrow a synchronous closure without allocating an erased function object.
template <class Operation> bool contain_host(Operation operation) noexcept
{
    return contain_host(
        [](void* context)
        {
            (*static_cast<Operation*>(context))();
        },
        &operation);
}

/// @brief A null slot selects the legacy exception API. A checked operation owns its slot.
using failure_slot = std::optional<script_failure>*;

/// @brief Preserve the first protected cause even if cleanup also rejects the operation.
template <class T, class Operation> script_result<T> checked_operation(Operation operation) noexcept
{
    std::optional<script_failure> failure;
    std::optional<script_result<T>> outcome;
    const auto completed = contain_host(
        [&]
        {
            if constexpr (std::is_void_v<T>)
            {
                operation(&failure);
                outcome.emplace(script_result<T>::success());
            }
            else
            {
                outcome.emplace(script_result<T>::success(operation(&failure)));
            }
        });
    if (!completed || failure)
    {
        return script_result<T>::failure(failure.value_or(script_failure{}));
    }

    return std::move(*outcome);
}
} // namespace atlas::scripting::detail
