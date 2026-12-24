/** @file @brief Publish dirty model values only at a caller-selected UI command boundary. */
#include "binding_state.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::ui_mvvm
{
/// @brief Preserve the original overflow diagnostics for callers requiring immediate publication.
void binding_session::publish()
{
    (void)impl_->publish(false);
}

/// @brief A full command frame leaves the complete dirty group pending for a later frame.
ui::command_capacity binding_session::try_publish()
{
    return impl_->publish(true);
}

/// @brief All live values are converted before checking space for the entire dirty group.
ui::command_capacity binding_session::impl::publish(bool defer_on_pressure)
{
    check();
    const operation_guard guard{busy};
    const diagnostics::operation_scope scope{destinations, {"ui.mvvm.publish", "ui.cpu"}};
    prepared.clear();
    for (auto& binding : state->bindings)
    {
        if (!binding.active)
        {
            continue;
        }

        if (!tree.contains(binding.target))
        {
            retire(binding);
            continue;
        }

        if (binding.dirty)
        {
            prepared.push_back({binding.target, binding.property,
                                to_ui(*model, binding.field, binding.property), producer, 0});
        }
    }

    if (prepared.empty())
    {
        return ui::command_capacity::available;
    }

    auto& commands = tree.commands();
    if (defer_on_pressure)
    {
        const auto capacity = commands.capacity_for(prepared.size());
        if (capacity != ui::command_capacity::available)
        {
            return capacity;
        }
    }
    else
    {
        commands.require_capacity(prepared.size());
    }

    for (auto& write : prepared)
    {
        commands.set(write.target, write.field, std::move(write.value), write.producer);
    }

    for (auto& binding : state->bindings)
    {
        binding.dirty = false;
    }

    return ui::command_capacity::available;
}
} // namespace atlas::ui_mvvm
