/** @file @brief Sparse owner semantic configuration and revalidated action delivery. */
#include "input_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
/// @brief Reuse the independent semantic validator for bounded UTF-8 and role checking.
bool validate_accessibility(const accessible_element& source)
{
    for (const auto* text : {&source.name, &source.description, &source.name_key,
                             &source.description_key, &source.value})
    {
        if (text->size() > 65536)
        {
            return false;
        }
    }

    accessibility::node value{{0, 1, 1},          {},          source.role, source.name,
                              source.description, source.value};
    value.number = source.number;
    value.minimum = source.minimum;
    value.maximum = source.maximum;
    value.invoke = source.invoke_action != 0;
    value.select = source.select_action != 0;
    if ((source.role == accessibility::role::tab && !source.select_action) ||
        (source.role == accessibility::role::checkbox && !source.invoke_action))
    {
        return false;
    }

    const std::array values{value};
    if (!accessibility::validate(values, {}).has_value())
    {
        return false;
    }

    for (const auto& key : {source.name_key, source.description_key})
    {
        const std::array keys{accessibility::node{{0, 1, 1}, {}, accessibility::role::text, key}};
        if (!accessibility::validate(keys, {}).has_value())
        {
            return false;
        }
    }

    if ((!source.name.empty() && !source.name_key.empty()) ||
        (!source.description.empty() && !source.description_key.empty()))
    {
        return false;
    }

    return true;
}

/// @brief Configuration is atomic and does not require decorative containers to bind handlers.
frame_status input_session::configure_accessibility(element_handle target, accessible_element value)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    if (!impl_->tree.contains(target))
    {
        return {frame_errc::invalid_request};
    }

    return impl_->set_accessibility(target, std::move(value));
}

/// @brief Replace an existing descriptor or admit a new one within the session budget.
frame_status input_session::impl::set_accessibility(element_handle target, accessible_element value)
{
    if (!validate_accessibility(value))
    {
        return {frame_errc::invalid_request};
    }

    if ((value.invoke_action || value.select_action) && value.name.empty() &&
        value.name_key.empty())
    {
        diagnostics::write(destinations, diagnostics::log_level::warning, "ui.accessibility",
                           "interactive element has no accessible name");
    }

    std::erase_if(accessible,
                  [&](const auto& entry)
                  {
                      return !tree.contains(entry.first);
                  });
    const auto found = std::ranges::lower_bound(accessible, target.index, {},
                                                [](const auto& entry)
                                                {
                                                    return entry.first.index;
                                                });
    if (found != accessible.end() && found->first == target)
    {
        found->second = std::move(value);
        return {};
    }

    if (accessible.size() >= limits.max_nodes)
    {
        return {frame_errc::capacity_exceeded};
    }

    accessible.insert(found, std::pair{target, std::move(value)});
    return {};
}

/// @brief Translate checked semantic channel failure without publishing partial metadata.
frame_status accessibility_status(const accessibility::channel_result<void>& outcome)
{
    using accessibility::channel_error;
    if (const auto* reason = outcome.error_if())
    {
        if (*reason == channel_error::wrong_thread)
        {
            return {frame_errc::wrong_thread};
        }

        if (*reason == channel_error::closed)
        {
            return {frame_errc::invalid_state};
        }

        if (*reason == channel_error::node_limit || *reason == channel_error::text_limit)
        {
            return {frame_errc::capacity_exceeded};
        }

        return {frame_errc::invalid_request};
    }

    return {};
}

/// @brief Sorted sparse metadata needs no map allocation in the input/capture hot paths.
const accessible_element* input_session::impl::accessibility_for(element_handle target) const
{
    const auto found = std::ranges::lower_bound(accessible, target.index, {},
                                                [](const auto& entry)
                                                {
                                                    return entry.first.index;
                                                });
    return found != accessible.end() && found->first == target ? &found->second : nullptr;
}

/// @brief Omitting a container does not remove its meaningful descendants.
frame_status input_session::reset_accessibility(element_handle target)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    std::erase_if(impl_->accessible,
                  [&](const auto& entry)
                  {
                      return entry.first == target;
                  });
    return {};
}

/// @brief Execution is serial, does not manufacture pointer packets, and rechecks live state.
frame_status input_session::process_accessibility(std::span<const accessibility::request> requests,
                                                  element_handle modal_root)
{
    if (const auto status = impl_ ? impl_->open() : initialization_; !status)
    {
        return status;
    }

    if (modal_root.generation && !impl_->tree.contains(modal_root))
    {
        return {frame_errc::invalid_request};
    }

    if (impl_->stage > 2 || requests.size() > impl_->limits.max_callbacks)
    {
        return {frame_errc::invalid_request};
    }

    const impl::guard guard{impl_->busy};
    const diagnostics::operation_measurement trace{impl_->destinations,
                                                   {"ui.accessibility.actions", "ui.dispatch"}};
    {
        for (const auto& request : requests)
        {
            const element_handle target{request.target.index, request.target.generation,
                                        request.target.session};
            const auto* descriptor = impl_->accessibility_for(target);
            if (!descriptor || !impl_->eligible(target))
            {
                continue;
            }

            if (modal_root.generation)
            {
                auto parent = target;
                while (parent.generation && parent != modal_root)
                {
                    parent = impl_->tree.parent(parent);
                }

                if (!parent.generation)
                {
                    continue;
                }
            }

            const auto& metadata = *descriptor;
            if (request.operation == accessibility::action::focus && impl_->focus_eligible(target))
            {
                impl_->set_focus(target);
            }
            else if (request.operation == accessibility::action::reveal)
            {
                impl_->reveal(target);
            }
            else
            {
                const auto id =
                    request.operation == accessibility::action::invoke   ? metadata.invoke_action
                    : request.operation == accessibility::action::select ? metadata.select_action
                                                                         : 0;
                if (!id && request.operation == accessibility::action::invoke &&
                    metadata.role == accessibility::role::button)
                {
                    (void)impl_->route({}, target, event_kind::activate);
                }

                if (id)
                {
                    input_event raw{.kind = input_kind::action};
                    raw.action =
                        input::action_event{.action = id, .phase = input::action_phase::performed};
                    (void)impl_->route(raw, target, event_kind::action);
                }
            }

            impl_->reconcile();
        }
    }

    return impl_->complete();
}
} // namespace atlas::ui
