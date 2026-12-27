/** @file @brief Exact parameter/default/choice decoding from loaded Lua registration tables. */
#include "lua_callable_fields.hpp"

namespace atlas::scripting::detail
{
namespace
{
/// @brief Choices remain integer values and labels, never executable conversions.
std::optional<std::vector<callable_choice>> read_choices(lua_vm& vm, int parameter)
{
    callable_field(vm.state, parameter, "choices");
    std::vector<callable_choice> result;
    if (!lua_isnil(vm.state, -1))
    {
        const auto count = callable_array<64>(vm.state, -1);
        if (!count)
        {
            return std::nullopt;
        }

        result.reserve(*count);
        for (std::size_t i = 1; i <= *count; ++i)
        {
            lua_rawgeti(vm.state, -1, static_cast<lua_Integer>(i));
            if (!lua_istable(vm.state, -1))
            {
                return std::nullopt;
            }

            const auto record = lua_absindex(vm.state, -1);
            if (!callable_fields(vm.state, record, {"label", "value"}))
            {
                return std::nullopt;
            }

            const auto label = callable_string(vm, record, "label");
            callable_field(vm.state, record, "value");
            if (!label || !lua_isinteger(vm.state, -1))
            {
                return std::nullopt;
            }

            result.push_back({*label, static_cast<std::int64_t>(lua_tointeger(vm.state, -1))});
            lua_pop(vm.state, 2);
        }
    }

    lua_pop(vm.state, 1);
    return result;
}
} // namespace

/// @brief The registry validates ordering, defaults and names after structural decoding.
std::optional<std::vector<callable_parameter>> read_callable_parameters(lua_vm& vm, int descriptor)
{
    callable_field(vm.state, descriptor, "parameters");
    std::vector<callable_parameter> result;
    if (!lua_isnil(vm.state, -1))
    {
        const auto count = callable_array<32>(vm.state, -1);
        if (!count)
        {
            return std::nullopt;
        }

        result.reserve(*count);
        for (std::size_t i = 1; i <= *count; ++i)
        {
            lua_rawgeti(vm.state, -1, static_cast<lua_Integer>(i));
            if (!lua_istable(vm.state, -1))
            {
                return std::nullopt;
            }

            const auto record = lua_absindex(vm.state, -1);
            if (!callable_fields(vm.state, record, {"name", "type", "default", "choices"}))
            {
                return std::nullopt;
            }

            callable_parameter parameter;
            auto name = callable_string(vm, record, "name");
            const auto type = callable_string(vm, record, "type");
            const auto kind = type ? callable_type(*type) : std::nullopt;
            if (!name || !kind)
            {
                return std::nullopt;
            }

            parameter.name = std::move(*name);
            parameter.type = *kind;
            callable_field(vm.state, record, "default");
            if (!lua_isnil(vm.state, -1))
            {
                parameter.default_value = vm.read(-1);
                if (!parameter.default_value)
                {
                    return std::nullopt;
                }
            }

            lua_pop(vm.state, 1);
            auto choices = read_choices(vm, record);
            if (!choices)
            {
                return std::nullopt;
            }

            parameter.choices = std::move(*choices);
            result.push_back(std::move(parameter));
            lua_pop(vm.state, 1);
        }
    }

    lua_pop(vm.state, 1);
    return result;
}
} // namespace atlas::scripting::detail
