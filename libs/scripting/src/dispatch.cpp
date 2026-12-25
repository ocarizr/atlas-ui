/** @file @brief Protected owner dispatch commits producer demands only after successful Lua return.
 */
#include "session_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <optional>

namespace atlas::scripting
{
namespace
{
/// @brief Reject an invalid protocol response before its producer batch becomes visible.
bool rejected_response(const result_validator& validate, std::span<const mvvm::value> results,
                       std::span<const mvvm::value_type> types, detail::failure_slot failure)
{
    if (!types.empty())
    {
        if (results.size() > types.size())
        {
            detail::reject(failure, "script returned too many protocol values");
            return true;
        }

        for (std::size_t i = 0; i < results.size(); ++i)
        {
            if (mvvm::type_of(results[i]) != types[i])
            {
                detail::reject(failure, "script result type mismatch");
                return true;
            }
        }
    }

    if (!validate || validate(results))
    {
        return false;
    }

    if (failure)
    {
        failure->emplace();
    }

    return true;
}
} // namespace

/// @brief Protect one call and atomically admit its model and native-work demands.
std::vector<mvvm::value>
session::impl::call(std::string_view name, std::span<const mvvm::value> args,
                    std::uint64_t native_request, std::span<const mvvm::value_type> result_types,
                    const result_validator& validate, detail::failure_slot failure)
{
    if ((!native_request && !available()) || !vm || stats.failed || !stats.frame ||
        model->inspect().frame != stats.frame || model->inspect().failed)
    {
        detail::reject(failure, "scripting needs a healthy admitted frame");
        return {};
    }

    if (name.empty() || !mvvm::validate_text(name, 128) || result_types.size() > 32 ||
        !detail::validate_values(args, limits.max_text_bytes))
    {
        detail::reject(failure, "invalid script call protocol");
        return {};
    }

    const detail::busy_guard guard{busy};
    if (interpreter && interpreter->dispatching)
    {
        detail::reject(failure, "shared Lua dispatch is reentrant");
        return {};
    }

    std::optional<detail::busy_guard> shared_guard;
    if (interpreter)
    {
        shared_guard.emplace(interpreter->dispatching);
    }

    diagnostics::operation_measurement scope{
        destinations, {vm->debugging() ? "script.call.debug" : "script.call", "script.cpu"}};

    {
        if (stats.calls == limits.max_calls)
        {
            scope.fail();
            fail();
            detail::reject(failure, "script frame call budget exhausted");
            return {};
        }

        ++stats.calls;
        if (vm->authored)
        {
            vm->authored->frame = stats.frame;
            vm->authored->request = native_request;
            vm->authored->observations = 0;
        }

        vm->listener_sequence = sequence;
        auto results = vm->call(name, args, failure);
        if (failure && *failure)
        {
            scope.fail();
            fail();
            return {};
        }

        if (model->inspect().frame != stats.frame || model->inspect().failed)
        {
            scope.fail();
            fail();
            detail::reject(failure, "model frame changed during script dispatch");
            return {};
        }

        if (rejected_response(validate, results, result_types, failure))
        {
            scope.fail();
            fail();
            return {};
        }

        if (!admit())
        {
            scope.fail();
            fail();
            detail::reject(failure, "model or work admission failed");
            return {};
        }

        return results;
    }
}
} // namespace atlas::scripting
