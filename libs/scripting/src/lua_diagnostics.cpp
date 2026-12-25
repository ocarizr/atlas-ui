/** @file @brief Bounded log, duration and numeric observations from protected Lua handlers. */
#include "session_state.hpp"
#include <array>
#include <cmath>

namespace atlas::scripting::detail
{
namespace
{
/// @brief Bound all authored emissions before any optional destination admission.
bool consume(authored_diagnostics& output)
{

    if (output.observations >= 64)
    {
        return false;
    }

    ++output.observations;
    return true;
}

/// @brief Borrow an exact Lua string held on the protected stack.
std::string_view text_at(lua_State* state, int index)
{
    if (lua_type(state, index) != LUA_TSTRING)
    {
        return {};
    }

    std::size_t size = 0;
    const auto* bytes = lua_tolstring(state, index, &size);
    return {bytes, size};
}

/// @brief Keep names and categories bounded with an explicit stable alphabet.
std::string_view key_at(lua_State* state, int index)
{
    const auto key = text_at(state, index);
    if (key.empty() || key.size() > 64 ||
        key.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
            std::string_view::npos)
    {
        return {};
    }

    return key;
}

/// @brief Format provenance only when an injected sink will receive it.
std::string origin(const authored_diagnostics& output, std::string_view source)
{
    const auto& identity = output.identity;
    auto result = "domain=" + std::to_string(identity.domain) +
                  " instance=" + std::to_string(identity.instance) +
                  " generation=" + std::to_string(identity.generation) +
                  " frame=" + std::to_string(output.frame);
    if (output.request)
    {
        result += " request=" + std::to_string(output.request);
    }

    result += " source=";
    result += source;
    return result;
}

/// @brief An authored severity is independent of the injected logger's filtering policy.
std::optional<diagnostics::log_level> severity(std::string_view name)
{
    constexpr std::array levels{std::string_view{"trace"}, std::string_view{"debug"},
                                std::string_view{"info"},  std::string_view{"warning"},
                                std::string_view{"error"}, std::string_view{"critical"}};
    for (std::size_t i = 0; i < levels.size(); ++i)
    {
        if (levels[i] == name)
        {
            return static_cast<diagnostics::log_level>(i);
        }
    }

    return {};
}

/// @brief Log admission is observational and does not mutate the producer command batch.
std::optional<bool> log(lua_State* state, authored_diagnostics& output, std::string_view source,
                        std::string_view& reason)
{
    if (lua_gettop(state) != 3)
    {
        reason = "diagnostic.log expects severity, category and message";
        return {};
    }

    const auto level = severity(text_at(state, 1));
    const auto category = key_at(state, 2);
    const auto message = text_at(state, 3);
    if (!level || category.empty() || lua_type(state, 3) != LUA_TSTRING ||
        !mvvm::validate_text(message, 2048))
    {
        reason = !level                              ? "invalid script diagnostic severity"
                 : category.empty()                  ? "invalid diagnostic key"
                 : lua_type(state, 3) != LUA_TSTRING ? "diagnostic expects a string"
                                                     : "invalid message or exceeded byte limit";
        return std::nullopt;
    }

    if (!output.log)
    {
        return false;
    }

    if (!consume(output))
    {
        return std::nullopt;
    }

    auto attributed = "[" + origin(output, source) + "] ";
    attributed += message;
    return output.log->write(*level, "lua." + std::string{category}, attributed);
}

/// @brief Copy at most eight raw dimensions; Lua metamethods never run during observation.
std::optional<diagnostics::metric_attributes> dimensions(lua_State* state, std::string_view& reason)
{
    diagnostics::metric_attributes result;
    if (lua_isnoneornil(state, 3))
    {
        return result;
    }

    lua_pushnil(state);
    while (lua_next(state, 3))
    {
        if (result.size() == 8)
        {
            reason = "diagnostic dimension limit exceeded";
            return {};
        }

        const auto key = key_at(state, -2);
        const auto value = text_at(state, -1);
        if (key.empty() || lua_type(state, -1) != LUA_TSTRING || !mvvm::validate_text(value, 128))
        {
            reason = key.empty() ? "invalid diagnostic key"
                     : lua_type(state, -1) != LUA_TSTRING
                         ? "diagnostic expects a string"
                         : "invalid dimension or exceeded byte limit";
            return std::nullopt;
        }

        result.emplace_back(key, value);
        lua_pop(state, 1);
    }

    return result;
}

/// @brief Observe a finite scalar through the registry's existing kind and cardinality rules.
std::optional<bool> metric(lua_State* state, authored_diagnostics& output,
                           diagnostics::metric_kind kind, std::string_view& reason)
{
    if (lua_gettop(state) < 2 || lua_gettop(state) > 3 || lua_type(state, 2) != LUA_TNUMBER ||
        (!lua_isnoneornil(state, 3) && lua_type(state, 3) != LUA_TTABLE))
    {
        reason = "diagnostic metric expects name, number and optional dimensions";
        return {};
    }

    const auto key = key_at(state, 1);
    const auto value = lua_tonumber(state, 2);
    if (key.empty() || !std::isfinite(value) ||
        (kind == diagnostics::metric_kind::counter && value < 0))
    {
        reason = key.empty() ? "invalid diagnostic key" : "invalid metric value";
        return {};
    }

    if (!output.metrics)
    {
        return false;
    }

    if (!consume(output))
    {
        return std::nullopt;
    }

    const auto name = "lua." + std::string{key};
    const auto attributes = dimensions(state, reason);
    if (!attributes)
    {
        return std::nullopt;
    }

    return kind == diagnostics::metric_kind::counter
               ? output.metrics->increment(name, value, *attributes)
               : output.metrics->set(name, value, *attributes);
}

/// @brief Own all borrowed labels while Lua executes or unwinds the callback.
struct duration
{
    diagnostics::profiler& capture; ///< Borrowed live profiler.
    std::string name;               ///< Owned authored label.
    std::string origin;             ///< Owned source and invocation provenance.
    diagnostics::profiler::clock::time_point start =
        diagnostics::profiler::clock::now(); ///< Start after constructing all observation labels.
    bool failed = false;                     ///< Protected call status.

    ~duration()
    {
        diagnostics::event_context context;
        context.result = failed ? "failed" : "succeeded";
        context.origin = origin;
        (void)capture.duration(name, "lua.scope", start, diagnostics::profiler::clock::now(),
                               context);
    } ///< Record once on success or protected failure.
};

/// @brief Preserve normal Lua result and error behavior under every capture policy.
int call_region(lua_vm& vm, std::string_view source)
{
    auto* state = vm.state;
    const auto name = key_at(state, 1);
    if (name.empty() || !lua_isfunction(state, 2))
    {
        return -1;
    }

    const auto arguments = lua_gettop(state) - 2;
    auto& output = *vm.authored;
    if constexpr (diagnostics::instrumentation_enabled)
    {
        if (output.profile && output.profile->enabled() && !vm.debugging())
        {
            if (!consume(output))
            {
                return -1;
            }

            duration observed{*output.profile, std::string{name}, origin(output, source)};
            observed.failed = lua_pcall(state, arguments, LUA_MULTRET, 0) != LUA_OK;
            if (observed.failed)
            {
                return -1;
            }

            return lua_gettop(state) - 1;
        }
    }

    if (lua_pcall(state, arguments, LUA_MULTRET, 0) != LUA_OK)
    {
        return -1;
    }

    return lua_gettop(state) - 1;
}
} // namespace

/// @brief Install a private table in only the explicitly opted-in behavior environment.
void lua_vm::install_diagnostics()
{
    lua_newtable(state);
    int code = 0;
    for (const auto* name : {"log", "scope", "increment", "gauge"})
    {
        lua_pushinteger(state, code++);
        lua_pushcclosure(state, diagnostic_native, 1);
        lua_setfield(state, -2, name);
    }

    lua_setglobal(state, "diagnostic");
}

/// @brief Preserve the first rejected diagnostic observation across the protected call.
int lua_vm::diagnostic_native(lua_State* state)
{
    return invoke_callback(
        state,
        [](lua_vm& self)
        {
            return self.observe_diagnostic(self.callback_code());
        },
        "script diagnostic failed");
}

/// @brief Only an admitted handler may produce authored observations, including on_result.
int lua_vm::observe_diagnostic(int code)
{
    if (!authored || operation_ != operation::call || loading || !authored->frame)
    {
        return reject("diagnostics require an admitted handler");
    }

    if (code == 1)
    {
        return call_region(*this, source_name_);
    }

    std::string_view reason = "script diagnostic observation budget exhausted";
    const auto accepted = code == 0 ? log(state, *authored, source_name_, reason)
                                    : metric(state, *authored,
                                             code == 2 ? diagnostics::metric_kind::counter
                                                       : diagnostics::metric_kind::gauge,
                                             reason);
    if (!accepted)
    {
        return reject(reason);
    }

    lua_pushboolean(state, *accepted);
    return 1;
}
} // namespace atlas::scripting::detail
