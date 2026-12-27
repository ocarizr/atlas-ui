/** @file @brief Strict bounded Lua descriptor fields under the protected registration trampoline.
 */
#pragma once
#include "callable_state.hpp"
#include <algorithm>
#include <optional>

namespace atlas::scripting::detail
{
/// @brief Reject undeclared record fields rather than silently dropping typos.
inline bool callable_fields(lua_State* state, int table,
                            std::initializer_list<std::string_view> names)
{
    table = lua_absindex(state, table);
    lua_pushnil(state);
    while (lua_next(state, table))
    {
        std::size_t length = 0;
        const auto* key =
            lua_type(state, -2) == LUA_TSTRING ? lua_tolstring(state, -2, &length) : nullptr;
        if (lua_type(state, -2) != LUA_TSTRING ||
            std::ranges::find(names, std::string_view{key, length}) == names.end())
        {
            lua_pop(state, 2);
            return false;
        }

        lua_pop(state, 1);
    }

    return true;
}

/// @brief Arrays must have exactly the consecutive integer keys reported by rawlen.
template <std::size_t Maximum>
inline std::optional<std::size_t> callable_array(lua_State* state, int table)
{
    if (!lua_istable(state, table))
    {
        return std::nullopt;
    }

    table = lua_absindex(state, table);
    const auto size = lua_rawlen(state, table);
    if (size > Maximum)
    {
        return std::nullopt;
    }

    std::size_t entries = 0;
    lua_pushnil(state);
    while (lua_next(state, table))
    {
        if (!lua_isinteger(state, -2) || lua_tointeger(state, -2) < 1 ||
            static_cast<std::size_t>(lua_tointeger(state, -2)) > size)
        {
            lua_pop(state, 2);
            return std::nullopt;
        }

        ++entries;
        lua_pop(state, 1);
    }

    if (entries != size)
    {
        return std::nullopt;
    }

    return size;
}

/// @brief Borrow metadata by exact key without allocating Lua strings or calling metamethods.
inline void callable_field(lua_State* state, int table, std::string_view field)
{
    table = lua_absindex(state, table);
    lua_pushnil(state);
    while (lua_next(state, table))
    {
        if (lua_type(state, -2) == LUA_TSTRING)
        {
            std::size_t len = 0;
            const auto* text = lua_tolstring(state, -2, &len);
            if (std::string_view{text, len} == field)
            {
                lua_remove(state, -2);
                return;
            }
        }

        lua_pop(state, 1);
    }

    lua_pushnil(state);
}

/// @brief Name fields have no numeric-to-string conversion and no embedded NUL identity.
inline std::optional<std::string> callable_string(lua_vm& vm, int table, const char* field)
{
    callable_field(vm.state, table, field);
    if (lua_type(vm.state, -1) != LUA_TSTRING)
    {
        lua_pop(vm.state, 1);
        return std::nullopt;
    }

    auto value = vm.read(-1);
    lua_pop(vm.state, 1);
    auto* text = value ? std::get_if<std::string>(&*value) : nullptr;
    if (!text || !mvvm::validate_text(*text, 128))
    {
        return std::nullopt;
    }

    return std::move(*text);
}

/// @brief Keep authored float/string spelling independent of internal MVVM enum labels.
inline std::optional<mvvm::value_type> callable_type(std::string_view type)
{
    if (type == "boolean")
    {
        return mvvm::value_type::boolean;
    }

    if (type == "integer")
    {
        return mvvm::value_type::integer;
    }

    if (type == "float" || type == "number")
    {
        return mvvm::value_type::number;
    }

    if (type == "string" || type == "text")
    {
        return mvvm::value_type::text;
    }

    return std::nullopt;
}

/// @brief Decode scalar/default/choice metadata without executing a registered implementation.
std::optional<std::vector<callable_parameter>> read_callable_parameters(lua_vm& vm, int descriptor);
} // namespace atlas::scripting::detail
