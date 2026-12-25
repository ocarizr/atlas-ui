/** @file @brief Exact typed slots and staged host demands without exposing pointers to scripts. */
#include "session_state.hpp"
#include <cmath>
#include <limits>

namespace atlas::scripting::detail
{
/// @brief Account direct scalar records and owned text in bounded host transport.
std::size_t payload_bytes(std::span<const mvvm::value> values)
{
    std::size_t bytes = values.size() * sizeof(mvvm::value);
    for (const auto& value : values)
    {
        if (const auto* text = std::get_if<std::string>(&value))
        {
            bytes += text->size();
        }
    }

    return bytes;
}

/// @brief Reject composite, nonfinite, invalid XML text and excessive protocol payloads.
bool validate_values(std::span<const mvvm::value> values, std::size_t max_text)
{

    if (values.size() > 32)
    {
        return false;
    }

    std::size_t bytes = 0;
    for (const auto& value : values)
    {
        if (const auto* text = std::get_if<std::string>(&value))
        {
            if (text->size() > max_text - bytes)
            {
                return false;
            }

            if (!mvvm::validate_text(*text, max_text))
            {
                return false;
            }

            bytes += text->size();
        }

        if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
        {
            return false;
        }
    }

    return true;
}

/// @brief Preserve scalar types when copying caller values into the Lua stack.
void lua_vm::push(const mvvm::value& data)
{
    if (const auto* logical = std::get_if<bool>(&data))
    {
        lua_pushboolean(state, *logical);
    }
    else if (const auto* integer = std::get_if<std::int64_t>(&data))
    {
        lua_pushinteger(state, *integer);
    }
    else if (const auto* number = std::get_if<double>(&data))
    {
        lua_pushnumber(state, *number);
    }
    else
    {
        const auto& text = std::get<std::string>(data);
        // Copy a potentially allocating string behind a nested protected call. Owners
        // of response values can then return normally on Lua allocation failure.
        if (!lua_checkstack(state, 2))
        {
            fault = script_failure{script_error::memory};
            return;
        }

        std::string_view borrowed{text};
        lua_pushcfunction(state,
                          [](lua_State* lua) -> int
                          {
                              const auto& bytes =
                                  *static_cast<const std::string_view*>(lua_touserdata(lua, 1));
                              lua_pushlstring(lua, bytes.data(), bytes.size());
                              return 1;
                          });
        lua_pushlightuserdata(state, &borrowed);
        const auto status = lua_pcall(state, 1, 1, 0);
        if (status != LUA_OK && !fault)
        {
            fault = script_failure{status == LUA_ERRMEM ? script_error::memory : script_error::lua};
        }
    }
}

/// @brief Copy bounded scalar results and reject implicit string or table coercion.
std::optional<mvvm::value> lua_vm::read(int index)
{

    switch (lua_type(state, index))
    {
        case LUA_TBOOLEAN:
            return lua_toboolean(state, index) != 0;
        case LUA_TNUMBER:
            if (lua_isinteger(state, index))
            {
                return static_cast<std::int64_t>(lua_tointeger(state, index));
            }
            return static_cast<double>(lua_tonumber(state, index));
        case LUA_TSTRING:
        {
            std::size_t size = 0;
            const auto* text = lua_tolstring(state, index, &size);
            if (size > limits.max_text_bytes)
            {
                return std::nullopt;
            }

            return std::string{text, size};
        }
        default:
            return std::nullopt;
    }
}

/// @brief Route rejected model calls through the protected native trampoline.
int lua_vm::native(lua_State* state)
{
    return invoke_callback(
        state,
        [](lua_vm& self)
        {
            return self.invoke_native(self.callback_code());
        },
        "model binding failed");
}

/// @brief Names resolve only when requested; returned integers preserve slot namespaces.
int lua_vm::resolve_name(int code)
{
    const auto& schema = model->description();
    if (lua_gettop(state) != 1 || lua_type(state, 1) != LUA_TSTRING)
    {
        return reject("slot resolution needs one string name");
    }

    auto encoded_name = read(1);
    if (!encoded_name)
    {
        return reject("invalid text argument");
    }

    const auto& name = std::get<std::string>(*encoded_name);
    if (!(code == 0   ? schema.field(name).schema
          : code == 1 ? schema.action(name).schema
                      : schema.event(name).schema))
    {
        return reject("unknown model slot");
    }

    const auto slot = code == 0   ? schema.field(name).index
                      : code == 1 ? schema.action(name).index
                                  : schema.event(name).index;
    lua_pushinteger(state, (static_cast<lua_Integer>(slot) + 1) * 4 + code);
    return 1;
}

/// @brief Native operation descriptions are staged until model admission succeeds.
int lua_vm::request_work(std::vector<mvvm::value> arguments)
{
    if (lua_type(state, 1) != LUA_TSTRING || requests.size() == limits.max_pending_work)
    {
        return reject("native request needs a bounded operation name");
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

    if (name.size() > limits.max_text_bytes - staged_text)
    {
        return reject("native request name exceeds aggregate text budget");
    }

    staged_text += name.size();
    if (name.empty() || next_request + requests.size() >=
                            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
    {
        return reject("native request identity/name exhausted");
    }

    const auto id = next_request + requests.size() + 1;
    requests.push_back({id, name, std::move(arguments), {}});
    lua_pushinteger(state, static_cast<lua_Integer>(id));
    return 1;
}

/// @brief Validate the complete scalar suffix before native or model admission.
bool lua_vm::read_arguments(std::vector<mvvm::value>& values)
{
    const auto top = lua_gettop(state);
    if (top < 1 || top > 33)
    {
        return false;
    }

    values.reserve(static_cast<std::size_t>(top - 1));
    for (int i = 2; i <= top; ++i)
    {
        auto value = read(i);
        if (!value)
        {
            return false;
        }

        values.push_back(std::move(*value));
    }

    return validate_values(values, limits.max_text_bytes);
}

/// @brief Stage typed host operations without publishing to model state during Lua execution.
int lua_vm::invoke_native(int code)
{
    if (code >= 10)
    {
        return stage_listener(code == 11);
    }

    const auto& schema = model->description();
    if (code < 3)
    {
        return resolve_name(code);
    }

    const auto kind = code == 7 ? 1 : code == 8 ? 2 : 0;
    if (code != 9 && (!lua_isinteger(state, 1) || lua_tointeger(state, 1) < 4 ||
                      lua_tointeger(state, 1) / 4 > std::numeric_limits<std::uint32_t>::max() ||
                      lua_tointeger(state, 1) % 4 != kind))
    {
        return reject("model slot must be a positive cached index");
    }

    const auto index = code == 9 ? 0U : static_cast<std::uint32_t>(lua_tointeger(state, 1) / 4 - 1);
    const mvvm::field_handle field{schema.identity(), index};
    if (code == 3)
    {
        if (lua_gettop(state) != 1)
        {
            return reject("model read needs one slot");
        }

        auto selected = model->read(field);
        if (!selected)
        {
            return reject("invalid model field");
        }

        push(*selected);
        return 1;
    }

    if (loading)
    {
        return reject("behavior initialization cannot produce demands");
    }

    if (lua_gettop(state) > 33 ||
        commands.size() + requests.size() + listeners.size() >= limits.max_commands)
    {
        return reject("script command/argument budget exhausted");
    }

    std::vector<mvvm::value> arguments;
    if (!read_arguments(arguments))
    {
        return reject("invalid scalar argument");
    }

    const auto text_bytes = payload_bytes(arguments) - arguments.size() * sizeof(mvvm::value);
    if (text_bytes > limits.max_text_bytes - staged_text)
    {
        return reject("script aggregate text budget exhausted");
    }

    staged_text += text_bytes;
    if (code == 9)
    {
        return request_work(std::move(arguments));
    }

    if (((code == 7 && !schema.accepts(mvvm::action_handle{schema.identity(), index}, arguments)) ||
         (code == 8 && !schema.accepts(mvvm::event_handle{schema.identity(), index}, arguments))))
    {
        fault.emplace().describe("model signal argument type, count or value mismatch");
        return -1;
    }

    mvvm::command command{field, mvvm::update_kind::assign, std::move(arguments)};
    if (code == 5 || code == 6)
    {
        command.update = code == 5 ? mvvm::update_kind::add_integer : mvvm::update_kind::add_number;
    }
    else if (code == 7)
    {
        command.target = mvvm::action_handle{schema.identity(), index};
    }
    else if (code == 8)
    {
        command.target = mvvm::event_handle{schema.identity(), index};
    }

    commands.push_back(std::move(command));
    return 0;
}
} // namespace atlas::scripting::detail
