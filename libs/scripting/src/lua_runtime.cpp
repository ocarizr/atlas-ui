/** @file @brief Protected Lua C++ execution, restricted libraries and PMR allocation bounds. */
#include "session_state.hpp"
#include <algorithm>
#include <cstring>

static_assert(LUA_VERSION_RELEASE_NUM == 50501, "Review the pinned Lua ABI before upgrading");
static_assert(std::is_same_v<lua_Number, double> && sizeof(lua_Integer) == sizeof(std::int64_t),
              "Script scalar conversion requires double and signed 64-bit Lua integers");

namespace atlas::scripting::detail
{
/// @brief Extra space carries a borrowed VM pointer; only owner-thread protected calls use it.
static lua_vm& context(lua_State* state)
{
    return **static_cast<lua_vm**>(lua_getextraspace(state));
}

/// @brief Implement bounded PMR reallocation without throwing through the allocator callback.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters) -- Lua fixes this allocator ABI order.
void* lua_vm::allocate(void* context, void* pointer, std::size_t old_size,
                       std::size_t new_size) noexcept
{
    auto& memory = *static_cast<lua_memory*>(context);
    const auto previous = pointer ? old_size : 0;
    if (new_size > memory.limit - (memory.used - previous) ||
        (new_size && memory.admit && !memory.admit(new_size)))
    {
        return nullptr;
    }

    void* replacement = nullptr;

    if (new_size)
    {
        replacement = memory.resource->allocate(new_size, alignof(std::max_align_t));
        if (pointer)
        {
            std::memcpy(replacement, pointer, std::min(old_size, new_size));
        }
    }

    if (pointer)
    {
        memory.resource->deallocate(pointer, old_size, alignof(std::max_align_t));
    }

    memory.used = memory.used - previous + new_size;
    memory.peak = std::max(memory.peak, memory.used);
    return replacement;
}

/// @brief Create a seeded interpreter and initialize permitted libraries under protection.
lua_vm::lua_vm(std::shared_ptr<mvvm::view_model> source, session_limits policy,
               std::shared_ptr<std::pmr::memory_resource> resource,
               std::shared_ptr<lua_host> shared,
               std::shared_ptr<const execution_bindings> capabilities,
               std::unique_ptr<authored_diagnostics> diagnostics, failure_slot failure)
    : model(std::move(source)), limits(std::move(policy)),
      host(shared ? std::move(shared)
                  : std::make_shared<lua_host>(limits, std::move(resource), failure)),
      bindings(std::move(capabilities)), memory(host->memory), commands(host->commands),
      requests(host->requests), listeners(host->listeners), authored(std::move(diagnostics))
{
    commands.reserve(limits.max_commands);
    requests.reserve(limits.max_pending_work);
    state = host->state;
    if (!state)
    {
        if (failure)
        {
            failure->emplace(script_failure{script_error::memory});
        }

        return;
    }

    protect(failure);
}

/// @brief Release every Lua allocation before releasing the retained PMR resource.
lua_vm::~lua_vm()
{
    if (!state)
    {
        return;
    }

    detach();
    release_environment();
}

/// @brief Raise a protected quota error at fixed instruction-count intervals.
void lua_vm::hook(lua_State* state, lua_Debug* event)
{
    auto& self = context(state);
    if (event->event == LUA_HOOKCOUNT && !self.privileged)
    {
        const auto interval = self.debugging() ? 1U : 100U;
        if (self.remaining <= interval)
        {
            if (!self.fault)
            {
                self.fault = script_failure{script_error::instruction_limit};
            }

            luaL_error(state, "script instruction budget exhausted");
        }

        self.remaining -= interval;
    }

    self.debug_event(event);
}

/// @brief Only replace existing registry slots, even when the allocator refuses every request.
static void select_environment(lua_State* state, int globals, int loaded_key, int loaded)
{
    lua_rawgeti(state, LUA_REGISTRYINDEX, globals);
    lua_rawseti(state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
    lua_rawgeti(state, LUA_REGISTRYINDEX, loaded_key);
    lua_rawgeti(state, LUA_REGISTRYINDEX, loaded);
    lua_rawset(state, LUA_REGISTRYINDEX);
}

/// @brief Restore stack/hook state and consume the original cause before any publication.
void lua_vm::protect(failure_slot failure)
{
    if (host->executing || host->owner != std::this_thread::get_id())
    {
        detail::reject(failure, "shared Lua interpreter is busy or foreign");
        return;
    }

    const busy_guard execution{host->executing};
    *static_cast<lua_vm**>(lua_getextraspace(state)) = this;
    const auto top = lua_gettop(state);

    /// @brief Restore stack balance even if constructing a native error message fails.
    struct stack_guard
    {
        lua_State* state; ///< Borrowed protected owner stack.
        int top;          ///< Restore on all protected outcomes.
        lua_vm& vm;       ///< Borrowed inputs expire with this entry.

        ~stack_guard()
        {
            lua_sethook(state, nullptr, 0, 0);
            lua_settop(state, top);
            *static_cast<lua_vm**>(lua_getextraspace(state)) = nullptr;
            vm.imports_.clear();
            vm.arguments_ = {};
            vm.text_ = {};
            vm.name_ = {};
            auto& host = *vm.host;
            if (host.loaded != LUA_NOREF)
            {
                select_environment(state, host.globals, host.loaded_key, host.loaded);
            }
        } ///< No script closers are exposed.
    } restore{state, top, *this};

    remaining = limits.max_instructions;

    fault.reset();
    if (environment_ != LUA_NOREF)
    {
        select_environment(state, environment_, host->loaded_key, loaded_);
    }

    lua_sethook(state, hook, hook_mask(), debugging() ? 1 : 100);
    lua_pushcfunction(state, enter);
    const auto status = lua_pcall(state, 0, 0, 0);
    lua_sethook(state, nullptr, 0, 0);
    if (status != LUA_OK || fault)
    {
        if (failure)
        {
            const auto origin = status == LUA_ERRMEM ? script_error::memory : script_error::lua;
            *failure = fault.value_or(script_failure{origin});
            if ((*failure)->message().empty() && status != LUA_OK &&
                lua_type(state, -1) == LUA_TSTRING)
            {
                std::size_t size = 0;
                const auto* bytes = lua_tolstring(state, -1, &size);
                (*failure)->describe({bytes, size});
            }

            return;
        }
    }
}

/// @brief Protect the VM entry with the same policy as nested Lua-to-host calls.
int lua_vm::enter(lua_State* state)
{
    return invoke_callback(
        state,
        [](lua_vm& self)
        {
            return self.execute();
        },
        "native behavior boundary failed");
}

/// @brief The operation selector is always a host-installed integer upvalue.
int lua_vm::callback_code() const
{
    return static_cast<int>(lua_tointeger(state, lua_upvalueindex(1)));
}

/// @brief Record an error without initiating Lua control transfer across owned temporaries.
int lua_vm::reject(std::string_view reason)
{
    if (!fault)
    {
        fault.emplace().describe(reason);
    }

    return -1;
}

/// @brief Raise only after the callback has returned and released all local C++ resources.
int lua_vm::invoke_callback(lua_State* state, int (*callback)(lua_vm&), const char* message)
{
    auto& self = context(state);
    if (!self.fault)
    {
        const auto count = callback(self);
        if (count >= 0 && !self.fault)
        {
            return count;
        }
    }

    return luaL_error(state, "%s", message);
}

/// @brief Copy only admitted scalar results before returning to the callback trampoline.
static bool collect_results(lua_vm& vm, std::vector<mvvm::value>& output)
{
    for (int i = 2; i <= lua_gettop(vm.state); ++i)
    {
        auto value = vm.read(i);
        if (!value)
        {
            return false;
        }

        output.push_back(std::move(*value));
    }

    return validate_values(output, vm.limits.max_text_bytes);
}

/// @brief Run the selected protected VM operation without exposing its Lua state.
int lua_vm::execute()
{
    auto& self = *this;
    if (self.operation_ == operation::attach)
    {
        return initialize_debugger();
    }

    if (self.operation_ == operation::initialize)
    {
        return initialize_environment();
    }

    if (self.operation_ == operation::load)
    {
        if (luaL_loadbufferx(state, self.text_.data(), self.text_.size(), self.source_name_.c_str(),
                             "t") != LUA_OK)
        {
            return lua_error(state);
        }

        lua_call(state, 0, 1);
        if (!lua_istable(state, -1))
        {
            return luaL_error(state, "behavior must return a handler table");
        }

        if (self.bindings && self.bindings->registry)
        {
            lua_pop(state, 1);
        }
        else
        {
            self.handlers_ = luaL_ref(state, LUA_REGISTRYINDEX);
        }

        return 0;
    }

    lua_rawgeti(state, LUA_REGISTRYINDEX, self.handlers_);
    lua_pushlstring(state, self.name_.data(), self.name_.size());
    lua_rawget(state, -2);
    self.found_ = lua_isfunction(state, -1);
    if (self.operation_ == operation::has || lua_isnil(state, -1))
    {
        return 0;
    }

    if (!self.found_)
    {
        return luaL_error(state, "behavior handler must be a function");
    }

    if (!lua_checkstack(state, static_cast<int>(self.arguments_.size()) + 4))
    {
        self.fault = script_failure{script_error::memory};
        return luaL_error(state, "behavior argument stack exhausted");
    }

    lua_pop(state, 1);
    lua_rawgeti(state, LUA_REGISTRYINDEX, host->director);
    lua_pushvalue(state, 1);
    lua_pushlstring(state, self.name_.data(), self.name_.size());
    const bool registered = self.bindings && self.bindings->registry;
    if (registered)
    {
        if (!push_callable_context())
        {
            return reject("Callable invocation requires a scoped context");
        }
    }

    for (const auto& argument : self.arguments_)
    {
        self.push(argument);
        if (fault)
        {
            return -1;
        }
    }

    lua_call(state, static_cast<int>(self.arguments_.size()) + (registered ? 3 : 2), LUA_MULTRET);
    if (lua_gettop(state) > 33)
    {
        return luaL_error(state, "behavior result limit exhausted");
    }

    return collect_results(self, self.results_) ? 0 : reject("invalid script result values");
}

/// @brief Accept text-only source that returns the session handler table.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters) -- Mirror Lua's source/chunk-name order.
void lua_vm::load(std::string_view text, std::string_view source_name, failure_slot failure)
{
    text_ = text;
    source_name_ = source_name;
    operation_ = operation::load;
    loading = true;
    protect(failure);
    loading = false;
}

/// @brief Check a raw handler-table member without running script metamethods.
bool lua_vm::has(std::string_view name)
{
    operation_ = operation::has;
    name_ = name;
    std::optional<script_failure> failure;
    protect(&failure);
    return !failure && found_;
}

/// @brief Clear prior staging before calling an optional handler and copying scalar results.
std::vector<mvvm::value> lua_vm::call(std::string_view name, std::span<const mvvm::value> args,
                                      failure_slot failure)
{
    operation_ = operation::call;
    name_ = name;
    arguments_ = args;
    results_.clear();
    commands.clear();
    requests.clear();
    listeners.clear();
    staged_text = 0;
    service_calls_ = 0;
    protect(failure);
    return std::move(results_);
}
} // namespace atlas::scripting::detail
