/** @file @brief Scalar-only bridge from LuaUnit to native test fixtures. */
#include "fixture.hpp"
#include <lauxlib.h>
#include <lua.h>
#include <type_traits>

namespace atlas::scripting::tests
{
namespace
{
/// @brief Share one case scope across runner stacks instead of copying it into a coroutine.
fixture*& active_fixture(lua_State* state)
{
    lua_rawgeti(state, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD);
    auto* main = lua_tothread(state, -1);
    lua_pop(state, 1);
    return *static_cast<fixture**>(lua_getextraspace(main));
}

/// @brief Return a bounded owned reason before returning control to the Lua stack.
bool reject(fixture& test, std::string_view reason)
{
    test.failure.describe(reason);
    return false;
}

/// @brief Preserve VM diagnostics even when a candidate failed before publication.
template <class T> bool accepted(fixture& test, const script_result<T>& result)
{
    if (const auto* error = result.error_if())
    {
        test.failure = *error;
        return false;
    }

    return true;
}

/// @brief Borrow exact bytes without coercion or calling a stack-unwinding checker.
std::string_view string_arg(lua_State* state, int index)
{
    if (lua_type(state, index) != LUA_TSTRING)
    {
        return {};
    }

    std::size_t size = 0;
    const auto* text = lua_tolstring(state, index, &size);
    return {text, size};
}

/// @brief Zero denotes an invalid frame, revision, sequence or test handle.
std::uint64_t identity(lua_State* state, int index)
{
    const auto id = lua_isinteger(state, index) ? lua_tointeger(state, index) : 0;
    return id > 0 ? static_cast<std::uint64_t>(id) : 0;
}

/// @brief Resolve fixture domain selection before entering the production API.
fixture_domain* side(fixture& test, lua_State* state)
{
    const auto name = string_arg(state, 1);
    if (name == "ui")
    {
        return &test.ui;
    }

    if (name == "application")
    {
        return &test.application;
    }

    reject(test, "test fixture domain must be ui or application");
    return nullptr;
}

/// @brief Preserve all original generation components on lookup.
fixture_instance* instance(fixture& test, lua_State* state)
{
    const auto id = identity(state, 1);
    if (!id || id > test.instances.size())
    {
        reject(test, "unknown instance");
        return nullptr;
    }

    return &test.instances[id - 1];
}

/// @brief Reject unsupported Lua values before starting a native operation.
bool values(fixture& test, lua_State* state, int first, std::vector<mvvm::value>& result)
{
    const auto last = lua_gettop(state);
    for (int i = first; i <= last; ++i)
    {
        switch (lua_type(state, i))
        {
            case LUA_TBOOLEAN:
                result.emplace_back(lua_toboolean(state, i) != 0);
                break;
            case LUA_TNUMBER:
                if (lua_isinteger(state, i))
                {
                    result.emplace_back(static_cast<std::int64_t>(lua_tointeger(state, i)));
                }
                else
                {
                    result.emplace_back(lua_tonumber(state, i));
                }
                break;
            case LUA_TSTRING:
                result.emplace_back(std::string{string_arg(state, i)});
                break;
            default:
                return reject(test, "test fixture protocol requires scalar values");
        }
    }

    return true;
}

/// @brief Return copied scalars to LuaUnit for assertions in the trusted harness.
void push_value(lua_State* state, const mvvm::value& data)
{
    std::visit(
        [state](const auto& item)
        {
            using type = std::remove_cvref_t<decltype(item)>; ///< Exact scalar alternative.
            if constexpr (std::is_same_v<type, bool>)
            {
                lua_pushboolean(state, item);
            }
            else if constexpr (std::is_same_v<type, std::int64_t>)
            {
                lua_pushinteger(state, item);
            }
            else if constexpr (std::is_same_v<type, double>)
            {
                lua_pushnumber(state, item);
            }
            else
            {
                lua_pushlstring(state, item.data(), item.size());
            }
        },
        data);
}

/// @brief Transfer errors or grow the Lua stack only after native producer temporaries retire.
template <bool (*Operation)(fixture&, lua_State*)> int invoke(lua_State* state)
{
    auto* test = active_fixture(state);
    if (!test)
    {
        return luaL_error(state, "test fixture is outside with_fixture");
    }

    test->reply.clear();
    test->failure = {};
    if (!Operation(*test, state))
    {
        const auto message = test->failure.message();
        if (message.empty())
        {
            return luaL_error(state, "test fixture operation rejected");
        }

        lua_pushlstring(state, message.data(), message.size());
        return lua_error(state);
    }

    const auto count = static_cast<int>(test->reply.size());
    luaL_checkstack(state, count, "test result stack exhausted");
    for (const auto& value : test->reply)
    {
        push_value(state, value);
    }

    return count;
}

/// @brief Release the entire native case before forwarding an assertion or Lua error to LuaUnit.
int with_fixture(lua_State* state)
{
    luaL_checktype(state, 1, LUA_TFUNCTION);
    auto& active = active_fixture(state);
    if (active)
    {
        return luaL_error(state, "nested test fixtures are not supported");
    }

    lua_pushvalue(state, 1);
    int status = LUA_OK;
    {
        fixture test;

        /// @brief Clear the borrowed pointer before the fixture destructor runs.
        struct reset_scope
        {
            fixture*& pointer; ///< Runner-local borrow, valid only for this callback.

            ~reset_scope()
            {
                pointer = nullptr;
            } ///< Release the borrow even on a Lua C++ unwind.
        } scope{active};

        if (!test.ui.ready || !test.application.ready)
        {
            lua_pop(state, 1);
            lua_pushliteral(state, "failed to initialize fixture model");
            status = LUA_ERRRUN;
        }
        else
        {
            active = &test;
            status = lua_pcall(state, 0, 0, 0);
        }
    }

    return status == LUA_OK ? 0 : lua_error(state);
}

/// @brief Publish an owned revision without allowing a behavior to open its source file.
bool publish(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    const std::string name{string_arg(state, 2)};
    return target && accepted(test, target->scripts.try_register_source(
                                        {name, identity(state, 3), "@lua_behavior/" + name + ".lua",
                                         std::string{string_arg(state, 4)}}));
}

/// @brief Issue a local ID only for an admitted generation.
bool retain(fixture& test, fixture_domain& owner, const script_result<instance_handle>& handle)
{
    if (!accepted(test, handle))
    {
        return false;
    }

    test.instances.push_back({&owner, *handle.value_if()});
    test.reply.emplace_back(static_cast<std::int64_t>(test.instances.size()));
    return true;
}

/// @brief Create a behavior from the selected domain's catalog and fixture ViewModel.
bool create(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    return target &&
           retain(test, *target,
                  target->scripts.try_create({std::string{string_arg(state, 2)}, "state"}));
}

/// @brief Retain the replacement without altering the previous generation's test ID.
bool reload(fixture& test, lua_State* state)
{
    auto* target = instance(test, state);
    return target &&
           retain(test, *target->owner, target->owner->scripts.try_reload(target->handle));
}

/// @brief Advance explicit logical time, admitting each model before its domain.
bool begin_frame(fixture& test, lua_State* state)
{
    const auto frame = identity(state, 1);
    for (auto* target : {&test.ui, &test.application})
    {
        if (!target->model->try_begin_frame(frame).has_value() ||
            !target->scripts.try_begin_frame(frame).has_value())
        {
            return reject(test, "test fixture frame rejected");
        }
    }

    return true;
}

/// @brief Route to the exact instance and own the handler's scalar results.
bool call(fixture& test, lua_State* state)
{
    auto* target = instance(test, state);
    std::vector<mvvm::value> args;
    if (!target || !values(test, state, 3, args))
    {
        return false;
    }

    auto result = target->owner->scripts.try_call(target->handle, string_arg(state, 2), args);
    if (!accepted(test, result))
    {
        return false;
    }

    test.reply = std::move(*result.value_if());
    return true;
}

/// @brief Dispatch a named handler in the domain's registration order.
bool dispatch(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    std::vector<mvvm::value> args;
    return target && values(test, state, 3, args) &&
           accepted(test, target->scripts.try_dispatch(string_arg(state, 2), args));
}

/// @brief Inspect a committed model value outside behavior execution.
bool read(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    if (!target)
    {
        return false;
    }

    auto result = target->model->try_read(string_arg(state, 2));
    if (!result)
    {
        return reject(test, "unknown field");
    }

    test.reply.push_back(std::move(*result));
    return true;
}

/// @brief Flush the model explicitly, independent of listener synchronization.
bool flush(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    return target &&
           (target->model->try_flush().has_value() || reject(test, "model dispatch failed"));
}

/// @brief Expose a checked domain phase as an explicit coordinator operation.
template <script_result<void> (domain::*Operation)() noexcept>
bool domain_phase(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    return target && accepted(test, (target->scripts.*Operation)());
}

/// @brief Preserve the previous batch if the owning domain rejects the transfer.
bool take_requests(fixture& test, lua_State* state)
{
    auto* target = side(test, state);
    if (!target)
    {
        return false;
    }

    auto result = target->scripts.try_take_requests();
    if (!accepted(test, result))
    {
        return false;
    }

    test.requests = std::move(*result.value_if());
    test.reply.emplace_back(static_cast<std::int64_t>(test.requests.size()));
    return true;
}

/// @brief Exercise the real worker completion transport deterministically.
bool complete(fixture& test, lua_State* state)
{
    const auto id = identity(state, 1);
    if (!id || id > test.requests.size())
    {
        return reject(test, "unknown request");
    }

    if (lua_type(state, 2) != LUA_TBOOLEAN)
    {
        return reject(test, "completion success must be boolean");
    }

    std::vector<mvvm::value> args;
    if (!values(test, state, 3, args))
    {
        return false;
    }

    const auto result = test.requests[id - 1].work.try_complete(args, lua_toboolean(state, 2) != 0);
    if (!result.has_value())
    {
        return reject(test, "completion payload rejected");
    }

    test.reply.emplace_back(*result.value_if());
    return true;
}

/// @brief Submit owned scalar ingress using production sequence and frame diagnostics.
bool post(fixture& test, lua_State* state)
{
    auto* target = instance(test, state);
    std::vector<mvvm::value> args;
    if (!target || !values(test, state, 5, args))
    {
        return false;
    }

    const auto admitted =
        target->owner->scripts.enqueue({target->handle, identity(state, 2), identity(state, 3),
                                        std::string{string_arg(state, 4)}, std::move(args)});
    if (const auto* error = admitted.error_if())
    {
        switch (*error)
        {
            case message_error::destination:
                return reject(test, "stale or disabled destination");
            case message_error::frame:
                return reject(test, "message frame mismatch");
            case message_error::sequence:
                return reject(test, "message sequence replay");
            case message_error::capacity:
                return reject(test, "message capacity exhausted");
            case message_error::payload:
                return reject(test, "invalid message payload");
        }
    }

    return true;
}
} // namespace

/// @brief Install fixture operations only on the trusted LuaUnit stack.
void push_fixture_api(lua_State* state)
{
    active_fixture(state) = nullptr;
    const luaL_Reg methods[] = {
        {"with_fixture", with_fixture},
        {"publish", invoke<publish>},
        {"create", invoke<create>},
        {"reload", invoke<reload>},
        {"begin_frame", invoke<begin_frame>},
        {"call", invoke<call>},
        {"dispatch", invoke<dispatch>},
        {"read", invoke<read>},
        {"flush", invoke<flush>},
        {"synchronize", invoke<domain_phase<&domain::try_synchronize>>},
        {"take_requests", invoke<take_requests>},
        {"complete", invoke<complete>},
        {"deliver_results", invoke<domain_phase<&domain::try_deliver_results>>},
        {"post", invoke<post>},
        {"deliver_messages", invoke<domain_phase<&domain::try_deliver_messages>>},
        {nullptr, nullptr}};
    luaL_newlib(state, methods);
}
} // namespace atlas::scripting::tests
