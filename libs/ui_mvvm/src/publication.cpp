/** @file @brief Publish dirty model values only at a caller-selected UI command boundary. */
#include "binding_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui_mvvm
{
/// @brief Preserve the original overflow diagnostics for callers requiring immediate publication.
bool binding_session::publish()
{
    return try_publish() == ui::command_capacity::available;
}

/// @brief A full command frame leaves the complete dirty group pending for a later frame.
ui::command_capacity binding_session::try_publish()
{
    return valid() ? impl_->publish() : ui::command_capacity::unavailable;
}

/// @brief All live values are converted before checking space for the entire dirty group.
ui::command_capacity binding_session::impl::publish()
{
    if (!check())
    {
        return ui::command_capacity::unavailable;
    }

    const operation_guard guard{busy};
    diagnostics::operation_measurement scope{destinations, {"ui.mvvm.publish", "ui.cpu"}};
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
            auto value = to_ui(*model, binding.field, binding.property);
            if (!value)
            {
                scope.fail();
                return ui::command_capacity::unavailable;
            }

            prepared.push_back({binding.target, binding.property, std::move(*value), producer, 0});
        }
    }

    if (prepared.empty())
    {
        return ui::command_capacity::available;
    }

    auto& commands = tree.commands();
    const auto capacity = commands.capacity_for(prepared.size());
    if (capacity != ui::command_capacity::available)
    {
        return capacity;
    }

    for (auto& write : prepared)
    {
        if (!commands.set(write.target, write.field, std::move(write.value), write.producer))
        {
            scope.fail();
            return ui::command_capacity::unavailable;
        }
    }

    for (auto& binding : state->bindings)
    {
        binding.dirty = false;
    }

    return ui::command_capacity::available;
}
} // namespace atlas::ui_mvvm
