/** @file @brief Restricted module loading from immutable catalog snapshots supplied by the caller.
 */
#include "session_state.hpp"
#include <algorithm>

namespace atlas::scripting::detail
{
/// @brief Keep original project/catalog failures across protected Lua error conversion.
int lua_vm::module_native(lua_State* state)
{
    return invoke_callback(
        state,
        [](lua_vm& self)
        {
            return self.load_module();
        },
        "catalog module failed");
}

/// @brief Cache only within this instance and reject recursive or excessively deep imports.
int lua_vm::load_module()
{
    if (!bindings || !bindings->source || lua_gettop(state) != 1 ||
        lua_type(state, 1) != LUA_TSTRING)
    {
        return reject("require needs one catalog identity");
    }

    std::size_t length = 0;
    const auto* bytes = lua_tolstring(state, 1, &length);
    const std::string_view identity{bytes, length};
    if (!mvvm::validate_text(identity, 128))
    {
        return reject("invalid script text or arguments");
    }

    lua_rawgeti(state, LUA_REGISTRYINDEX, modules_);
    lua_pushvalue(state, 1);
    lua_rawget(state, -2);
    if (!lua_isnil(state, -1))
    {
        return 1;
    }

    lua_pop(state, 1);
    if (imports_.size() >= 32 ||
        std::find(imports_.begin(), imports_.end(), identity) != imports_.end())
    {
        return reject("cyclic or excessive catalog module dependency");
    }

    imports_.emplace_back(identity);

    {
        /// @brief Protected nested loads release their dependency before returning to Lua.
        struct import_guard
        {
            std::vector<std::string>& stack; ///< Borrowed owner-only import stack.

            ~import_guard()
            {
                stack.pop_back();
            } ///< Unwind after both native and Lua failures.
        } restore{imports_};

        const auto source = bindings->source(identity);
        if (source.text.empty())
        {
            return reject("unknown catalog module identity");
        }

        const std::string source_name{source.name};
        if (luaL_loadbufferx(state, source.text.data(), source.text.size(), source_name.c_str(),
                             "t") != LUA_OK)
        {
            return reject("catalog module compilation failed");
        }

        if (lua_pcall(state, 0, 1, 0) != LUA_OK)
        {
            return reject("catalog module execution failed");
        }

        if (lua_isnil(state, -1))
        {
            return reject("catalog module must return a value");
        }
    }
    lua_pushvalue(state, 1);
    lua_pushvalue(state, -2);
    lua_rawset(state, -4);
    return 1;
}
} // namespace atlas::scripting::detail
