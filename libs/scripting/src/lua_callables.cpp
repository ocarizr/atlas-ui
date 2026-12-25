/** @file @brief Protected registry DSL and injected scalar-only invocation capabilities. */
#include "lua_callable_fields.hpp"

namespace atlas::scripting::detail
{
/// @brief Discovery exposes registration only; model/native capabilities are not available.
void lua_vm::initialize_callables()
{
    lua_pushnil(state);
    lua_setglobal(state, "model");
    lua_newtable(state);
    handlers_ = luaL_ref(state, LUA_REGISTRYINDEX);
    for (const auto& item : {std::pair{"actions", -1}, std::pair{"navigation_conditions", -2}})
    {
        lua_newtable(state);
        lua_pushinteger(state, item.second);
        lua_pushcclosure(state, callable_native, 1);
        lua_setfield(state, -2, "register");
        lua_setglobal(state, item.first);
    }
}

/// @brief Preserve host error types through the same protected C++ Lua boundary as behaviors.
int lua_vm::callable_native(lua_State* state)
{
    return invoke_callback(
        state,
        [](lua_vm& self)
        {
            const auto code = self.callback_code();
            return code < 0 ? self.register_callable(code == -2)
                            : self.invoke_callable_context(code);
        },
        "callable registry boundary failed");
}

/// @brief Registration stores implementation references privately and copies only bounded metadata.
int lua_vm::register_callable(bool condition)
{
    if (!loading || !bindings || !bindings->registry || lua_gettop(state) != 1 ||
        !lua_istable(state, 1))
    {
        return reject("Callable registration requires module initialization and one descriptor");
    }

    if (!callable_fields(
            state, 1,
            {"id", "label", "category", "parameters", condition ? "evaluate" : "execute"}))
    {
        return reject("Unknown callable descriptor field");
    }

    auto& registry = *bindings->registry;
    {
        auto id = callable_string(*this, 1, "id");
        auto label = callable_string(*this, 1, "label");
        auto category = callable_string(*this, 1, "category");
        auto parameters = read_callable_parameters(*this, 1);
        if (!id || !label || !category || !parameters)
        {
            return reject("Invalid callable metadata");
        }

        callable_descriptor descriptor;
        descriptor.id = std::move(*id);
        descriptor.label = std::move(*label);
        descriptor.category = std::move(*category);
        descriptor.kind = condition ? callable_kind::condition : callable_kind::action;
        descriptor.parameters = std::move(*parameters);
        if (!validate_callable(registry.origin, descriptor))
        {
            return reject("Invalid callable descriptor");
        }

        if (registry.definitions.size() >= 512 || std::ranges::any_of(registry.definitions,
                                                                      [&](const auto& item)
                                                                      {
                                                                          return item.id ==
                                                                                 descriptor.id;
                                                                      }))
        {
            return reject("Duplicate callable ID or exhausted module capacity");
        }

        const auto bytes = callable_metadata_bytes(descriptor);
        if (bytes > std::size_t{8} * 1024 * 1024 - registry.bytes)
        {
            return reject("Callable module metadata budget exhausted");
        }

        registry.bytes += bytes;
        registry.definitions.push_back(std::move(descriptor));
    }
    lua_rawgeti(state, LUA_REGISTRYINDEX, handlers_);
    callable_field(state, 1, "id");
    callable_field(state, 1, condition ? "evaluate" : "execute");
    if (!lua_isfunction(state, -1))
    {
        return reject("Callable descriptor requires a function");
    }

    lua_rawset(state, -3);
    lua_pop(state, 1);

    return 0;
}

/// @brief The caller cannot supply or retain an authored context parameter.
bool lua_vm::push_callable_context()
{
    if (!callable_scope)
    {
        return false;
    }

    lua_newtable(state);
    int code = 0;
    for (const auto* name : {"get", "set", "invoke", "emit", "request"})
    {
        lua_pushinteger(state, code++);
        lua_pushcclosure(state, callable_native, 1);
        lua_setfield(state, -2, name);
    }

    return true;
}

/// @brief Every producer call checks read-only permission before staging a command or request.
int lua_vm::invoke_callable_context(int operation)
{
    if (!callable_scope || loading || lua_gettop(state) < 1 || lua_gettop(state) > 33 ||
        lua_type(state, 1) != LUA_TSTRING)
    {
        return reject("Callable context needs a field/operation name and bounded arguments");
    }

    auto encoded_name = read(1);
    if (!encoded_name)
    {
        return reject("invalid text argument");
    }

    const auto& name = std::get<std::string>(*encoded_name);
    if (operation == 0)
    {
        if (lua_gettop(state) != 1)
        {
            return reject("Context get requires one field name");
        }

        const condition_context context{*callable_scope};
        const auto value = context.get(name);
        if (!value)
        {
            return reject("Unknown callable field");
        }

        push(*value);
        return 1;
    }

    if (!callable_scope->demand())
    {
        return reject("Callable operation refused");
    }

    std::vector<mvvm::value> arguments;
    if (!read_arguments(arguments))
    {
        return reject("invalid scalar argument");
    }

    action_context context{*callable_scope};
    if (operation == 1)
    {
        if (arguments.size() != 1)
        {
            return reject("Context set requires one scalar value");
        }

        if (!context.set(name, std::move(arguments.front())))
        {
            return reject("Callable operation failed");
        }
    }
    else if (operation == 2)
    {
        if (!context.invoke(name, arguments))
        {
            return reject("Callable operation failed");
        }
    }
    else if (operation == 3)
    {
        if (!context.emit(name, arguments))
        {
            return reject("Callable operation failed");
        }
    }
    else if (operation == 4)
    {
        if (!context.request(name, arguments))
        {
            return reject("Callable operation failed");
        }
    }
    else
    {
        return reject("Unknown callable context operation");
    }

    return 0;
}
} // namespace atlas::scripting::detail
