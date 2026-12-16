/** @file @brief Compile-only validation of editor-facing Lua Event handler declarations. */
#include "session_state.hpp"
#include <algorithm>
#include <set>

namespace atlas::scripting
{
namespace
{
/// @brief Trim horizontal whitespace and the CR in a CRLF source line.
std::string_view trim(std::string_view value)
{
    const auto first = value.find_first_not_of(" \t\r");
    return first == std::string_view::npos
               ? std::string_view{}
               : value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}

/// @brief Accept the Lua identifier spelling used for handler table keys.
bool valid_name(std::string_view name)
{
    static constexpr std::string_view initial =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
    return !name.empty() && name.size() <= 128 && initial.find(name.front()) != initial.npos &&
           std::ranges::all_of(name.substr(1),
                               [](char value)
                               {
                                   return initial.find(value) != initial.npos ||
                                          (value >= '0' && value <= '9');
                               });
}
} // namespace

/// @brief Keep source admission bounded and consume only leading short comments.
std::vector<std::string> declared_event_handlers(std::string_view source)
{
    constexpr session_limits limits;
    if (source.empty() || source.size() > limits.max_source_bytes)
    {
        throw std::invalid_argument("Invalid Lua source length");
    }

    auto resource =
        std::shared_ptr<std::pmr::memory_resource>{std::pmr::get_default_resource(), [](auto*)
                                                   {
                                                   }};
    detail::lua_memory memory{std::move(resource), 0, 0, limits.max_memory_bytes};
    const std::unique_ptr<lua_State, decltype(&lua_close)> parser{
        lua_newstate(detail::lua_vm::allocate, &memory, 0), lua_close};
    if (!parser)
    {
        throw std::bad_alloc{};
    }

    if (luaL_loadbufferx(parser.get(), source.data(), source.size(), "widget Lua", "t") != LUA_OK)
    {
        const auto* message = lua_tostring(parser.get(), -1);
        throw std::invalid_argument(message ? message : "Could not compile widget Lua");
    }

    constexpr std::string_view marker = "---@atlas-handler";
    std::set<std::string, std::less<>> names;
    while (!source.empty())
    {
        const auto next = source.find('\n');
        const auto line = trim(source.substr(0, next));
        if (!line.empty() && (!line.starts_with("--") || line.starts_with("--[")))
        {
            break;
        }

        if (line.starts_with(marker))
        {
            const auto suffix = line.substr(marker.size());
            const auto name = trim(suffix);
            if (suffix.empty() || (suffix.front() != ' ' && suffix.front() != '\t') ||
                !valid_name(name) || !names.emplace(name).second)
            {
                throw std::invalid_argument("Invalid or duplicate @atlas-handler declaration");
            }
        }

        source.remove_prefix(next == source.npos ? source.size() : next + 1);
    }

    return {names.begin(), names.end()};
}
} // namespace atlas::scripting
