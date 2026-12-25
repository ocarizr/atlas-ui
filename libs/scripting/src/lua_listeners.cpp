/** @file @brief Script subscription producers validate slots without touching active listeners. */
#include "session_state.hpp"
#include <limits>

namespace atlas::scripting::detail
{
/// @brief Stage one bounded scoped edit; no subscriptions change during Lua execution.
int lua_vm::stage_listener(bool remove)
{
    if (loading || commands.size() + requests.size() + listeners.size() >= limits.max_commands)
    {
        return reject("listener edits require an admitted bounded handler");
    }

    if (remove)
    {
        if (lua_gettop(state) != 1 || !lua_isinteger(state, 1) || lua_tointeger(state, 1) <= 0)
        {
            return reject("unsubscribe needs a positive scoped token");
        }

        listeners.push_back({static_cast<std::uint64_t>(lua_tointeger(state, 1)), {}, {}});
        return 0;
    }

    if (lua_gettop(state) != 2 || !lua_isinteger(state, 1) || lua_tointeger(state, 1) < 4 ||
        lua_type(state, 2) != LUA_TSTRING)
    {
        return reject("subscribe needs a resolved slot and handler name");
    }

    const auto encoded = static_cast<std::uint64_t>(lua_tointeger(state, 1));
    const auto raw = encoded / 4 - 1;
    if (raw > std::numeric_limits<std::uint32_t>::max() || encoded % 4 == 3)
    {
        return reject("invalid subscription namespace or slot");
    }

    const auto index = static_cast<std::uint32_t>(raw);
    const auto& schema = model->description();
    listener_change change;
    if (encoded % 4 == 0)
    {
        change.slot = mvvm::field_handle{schema.identity(), index};
        if (!schema.type(std::get<mvvm::field_handle>(change.slot)))
        {
            return reject("invalid field subscription");
        }
    }
    else if (encoded % 4 == 1)
    {
        if (index >= schema.describe().actions.size())
        {
            return reject("invalid action subscription");
        }

        change.slot = mvvm::action_handle{schema.identity(), index};
    }
    else
    {
        if (index >= schema.describe().events.size())
        {
            return reject("invalid event subscription");
        }

        change.slot = mvvm::event_handle{schema.identity(), index};
    }

    auto name = read(2);
    if (!name)
    {
        return reject("invalid handler name");
    }

    change.handler = std::get<std::string>(*name);
    if (!mvvm::validate_text(change.handler, 128))
    {
        return reject("invalid script text or arguments");
    }

    lua_rawgeti(state, LUA_REGISTRYINDEX, handlers_);
    lua_pushvalue(state, 2);
    lua_rawget(state, -2);
    if (!lua_isfunction(state, -1))
    {
        return reject("script observer handler is missing");
    }

    lua_pop(state, 2);
    if (listener_sequence >= static_cast<std::uint64_t>(std::numeric_limits<lua_Integer>::max()))
    {
        return reject("script listener identities exhausted");
    }

    change.token = ++listener_sequence;
    listeners.push_back(std::move(change));
    lua_pushinteger(state, static_cast<lua_Integer>(listener_sequence));
    return 1;
}
} // namespace atlas::scripting::detail
