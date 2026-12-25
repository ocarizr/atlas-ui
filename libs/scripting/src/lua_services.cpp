/** @file @brief Direct scalar services preserve errors without exposing interpreter objects. */
#include "session_state.hpp"

namespace atlas::scripting::detail
{
/// @brief No project frame or result remains live when Lua starts unwinding.
int lua_vm::service_native(lua_State* state)
{
    return invoke_callback(
        state,
        [](lua_vm& self)
        {
            return self.call_service();
        },
        "synchronous service failed");
}

/// @brief Execution is bounded, synchronous and restricted to owned scalar protocols.
int lua_vm::call_service()
{
    if (loading || !bindings || !bindings->service || lua_gettop(state) < 1 ||
        lua_gettop(state) > 33 || lua_type(state, 1) != LUA_TSTRING ||
        ++service_calls_ > limits.max_commands)
    {
        return reject("service needs a bounded admitted call and identity");
    }

    auto encoded_name = read(1);
    if (!encoded_name)
    {
        return reject("invalid text argument");
    }

    const auto& name = std::get<std::string>(*encoded_name);
    if (!mvvm::validate_text(name, 128))
    {
        return reject("invalid script text or arguments");
    }

    std::vector<mvvm::value> arguments;
    if (!read_arguments(arguments))
    {
        return reject("invalid scalar argument");
    }

    auto response = bindings->service(name, arguments);
    if (const auto* failure = response.error_if())
    {
        fault = *failure;
        return -1;
    }

    const auto& result = *response.value_if();
    if (!validate_values(result, limits.max_text_bytes))
    {
        return reject("invalid script text or arguments");
    }

    if (!lua_checkstack(state, static_cast<int>(result.size())))
    {
        fault = script_failure{script_error::memory};
        return -1;
    }

    for (const auto& value : result)
    {
        push(value);
        if (fault)
        {
            return -1;
        }
    }

    return static_cast<int>(result.size());
}
} // namespace atlas::scripting::detail
