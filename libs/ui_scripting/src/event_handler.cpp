/** @file @brief UI event dispatch produces model demands without entering Lua from worker jobs. */
#include "drag_protocol.hpp"
#include <array>
#include <atlas/diagnostics/services.hpp>
#include <atlas/ui_scripting/event_handler.hpp>

namespace atlas::ui_scripting
{
/// @brief Retain the behavior handle and validate ownership at each dispatch.
event_handler::event_handler(std::shared_ptr<scripting::session> behavior,
                             diagnostics::services destinations)
    : behavior_(std::move(behavior)), destinations_(std::move(destinations))
{
}

/// @brief Defer generation checks to the domain dispatch boundary.
event_handler::event_handler(std::shared_ptr<scripting::domain> runtime,
                             scripting::instance_handle instance,
                             diagnostics::services destinations)
    : domain_(std::move(runtime)), instance_(instance), destinations_(std::move(destinations))
{
}

/// @brief Release the retained behavior outside active UI dispatch.
event_handler::~event_handler()
{
    if (owner_ != std::this_thread::get_id())
    {
        std::terminate();
    }
}

/// @brief Forward scalar lifecycle/input metadata without producing direct tree writes.
ui::event_response event_handler::on_event(const ui::routed_event& event, ui::command_buffer&)
{
    if (owner_ != std::this_thread::get_id() || (!domain_ && !behavior_))
    {
        return {.stop = true, .rejected = true};
    }

    static constexpr std::array names{
        "start",          "enable",         "disable",       "end",           "process_input",
        "tick",           "late_tick",      "end_frame",     "pointer_move",  "pointer_down",
        "pointer_up",     "pointer_cancel", "pointer_enter", "pointer_leave", "capture_lost",
        "key_down",       "key_up",         "focus_gained",  "focus_lost",    "action",
        "ensure_visible", "pointer_scroll", "activate",      "drag_prepare",  "drag_started",
        "drag_query",     "drag_enter",     "drag_over",     "drag_leave",    "drag_drop",
        "drag_completed", "drag_cancelled"};
    const auto kind = static_cast<std::size_t>(event.kind);
    if (kind >= names.size())
    {
        return {.stop = true, .rejected = true};
    }

    diagnostics::operation_measurement scope{destinations_, {"ui.script.event", "ui.dispatch"}};
    const auto args = detail::arguments(event);
    const bool drag = event.kind >= ui::event_kind::drag_prepare;
    const auto arguments = std::span<const mvvm::value>{args}.first(drag ? 18 : 10);
    const std::array<mvvm::value_type, 9> types{
        mvvm::value_type::boolean, mvvm::value_type::boolean, mvvm::value_type::boolean,
        mvvm::value_type::boolean, mvvm::value_type::boolean, mvvm::value_type::text,
        mvvm::value_type::text,    mvvm::value_type::integer, mvvm::value_type::integer};
    std::optional<ui::event_response> response;
    const auto results = std::span<const mvvm::value_type>{types}.first(drag ? 9 : 5);
    const scripting::result_validator validate = [&](std::span<const mvvm::value> values)
    {
        response = detail::response(values, event.kind);
        return response.has_value();
    };
    const auto dispatched =
        domain_ ? domain_->try_call(instance_, names[kind], arguments, results, validate)
                : behavior_->try_call(names[kind], arguments, results, validate);
    if (!dispatched.has_value() || !response)
    {
        scope.fail();
        return {.stop = true, .rejected = true};
    }

    return std::move(*response);
}
} // namespace atlas::ui_scripting
