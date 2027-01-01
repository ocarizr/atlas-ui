/** @file @brief Shared interpreter, routed events and behavior replacement across generations. */
#include "../consumer_support/probe_resource.hpp"
#include "sample.hpp"
#include <atlas/ui_scripting/event_handler.hpp>

namespace atlas::behavior
{
/// @brief Every successful dispatch changes observable model state.
constexpr auto code = "local c=model.field('count');return "
                      "{pointer_down=function()model.add_integer(c,1);return false,true end}";

/// @brief Warm one frame and charge the next through the model flush.
bool dispatch(scripting::domain& runtime, mvvm::view_model& model,
              const std::vector<std::unique_ptr<ui_scripting::event_handler>>& handlers,
              const ui::routed_event& event, ui::command_buffer& commands, sample& events)
{
    const auto count = handlers.size();
    for (std::uint64_t frame = 1; frame <= 2; ++frame)
    {
        model.begin_frame(frame);
        runtime.begin_frame(frame);
        if (frame == 2)
        {
            events.start();
        }

        for (auto& handler : handlers)
        {
            if (!handler->on_event(event, commands).capture_pointer)
            {
                return false;
            }
        }

        if (!model.flush() || model.integer(model.description().field("count")) !=
                                  static_cast<std::int64_t>(frame * count))
        {
            return false;
        }
    }

    return events.finish("events", count, {256, 3 * count});
}

/// @brief Create independent environments from the registered button source.
bool instantiate(scripting::domain& runtime, std::size_t count,
                 std::vector<scripting::instance_handle>& instances)
{
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto instance = runtime.try_create({"button", "hud"});
        if (!instance.value_if())
        {
            return false;
        }

        instances.push_back(*instance.value_if());
    }

    return true;
}

/// @brief Separate the VM from per-widget adapters and check stale handles after reload.
bool route(std::size_t count)
{
    auto memory = std::make_shared<benchmarks::probe_resource>();
    auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"state", {{"count", std::int64_t{0}}}}));
    sample boot, attach, events, failed, reload;
    {
        std::vector<scripting::instance_handle> instances;
        instances.reserve(count);
        boot.start();
        auto runtime = std::make_shared<scripting::domain>(scripting::session_limits{}, memory);
        if (!runtime->bind_context("hud", model) ||
            !runtime->register_source({"button", 1, "@button.lua", code}))
        {
            return false;
        }

        if (!instantiate(*runtime, count, instances))
        {
            return false;
        }

        const auto initial = runtime->inspect();
        if (!boot.finish("domain", count, {16384 + 3072 * count}) || initial.instances != count ||
            initial.interpreters != 1 || !initial.lua_bytes)
        {
            return false;
        }

        attach.start();
        std::vector<std::unique_ptr<ui_scripting::event_handler>> handlers;
        handlers.reserve(count);
        for (auto instance : instances)
        {
            handlers.push_back(std::make_unique<ui_scripting::event_handler>(runtime, instance));
        }

        if (!attach.finish("handlers", count, {144 * count}))
        {
            return false;
        }

        ui::command_buffer commands;
        ui::routed_event event{};
        event.kind = ui::event_kind::pointer_down;
        if (!dispatch(*runtime, *model, handlers, event, commands, events))
        {
            return false;
        }

        auto& first = instances.front();
        if (!runtime->register_source({"button", 2, "@button.lua", "return {"}))
        {
            return false;
        }

        failed.start();
        const auto rejected = runtime->try_reload(first);
        if (!failed.finish("syntax", count, {2816}) || !rejected.error_if() ||
            rejected.error_if()->code != scripting::script_error::lua || !runtime->inspect(first))
        {
            return false;
        }

        if (!runtime->register_source({"button", 3, "@button.lua", code}))
        {
            return false;
        }

        reload.start();
        const auto replacement = runtime->try_reload(first);
        if (!reload.finish("replace", count, {3072}) || !replacement.value_if() ||
            !handlers.front()->on_event(event, commands).rejected)
        {
            return false;
        }

        first = *replacement.value_if();
        for (auto instance : instances)
        {
            if (!runtime->remove(instance))
            {
                return false;
            }
        }

        const auto end = runtime->inspect();
        std::cout << "lua_initial_retired_peak_pmr_peak," << count << ',' << initial.lua_bytes
                  << ',' << end.lua_bytes << ',' << end.lua_peak_bytes << ',' << memory->peak
                  << '\n';
        if (!presentation::within_budget("lua", end.lua_peak_bytes, 40960 + 8192 * count) ||
            end.instances || !runtime->shutdown())
        {
            return false;
        }
    }
    return !memory->live && boot.balanced() && attach.balanced() && events.balanced() &&
           failed.balanced() && reload.balanced();
}
} // namespace atlas::behavior

/// @brief Check both workload sizes in one process.
int main()
{
    return atlas::behavior::route(1) && atlas::behavior::route(32) ? 0 : 1;
}
