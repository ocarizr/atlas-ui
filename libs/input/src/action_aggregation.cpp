/** @file @brief Priority consumption, typed composites and deterministic modifier ordering. */
#include "input_state.hpp"
#include <cmath>

namespace atlas::input
{
namespace
{
/// @brief Aggregation cannot silently overflow the public float value format.
bool add(float& destination, float contribution)
{
    const auto value = static_cast<double>(destination) + contribution;
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
    {
        return false;
    }

    destination = static_cast<float>(value);
    return true;
}
} // namespace

/// @brief Matching controls are contiguous; work is bounded by mappings and device capacity.
input_status input_system::impl::aggregate()
{
    for (auto& a : actions)
    {
        a.sum = {};
        a.winner = 0;
        a.selected_epoch = 0;
    }

    for (auto& c : controls)
    {
        c.claim = 0;
    }

    for (const auto index : order)
    {
        const auto& context = contexts[index];
        if (!context.enabled)
        {
            continue;
        }

        for (const auto& b :
             std::span{bindings.begin(), bindings.size()}.subspan(context.begin, context.count))
        {
            auto& a = actions[b.action];
            if (a.winner && a.winner != context.id)
            {
                continue;
            }

            a.winner = context.id;
            a.selected_epoch = context.activated;
            const auto family = std::pair{b.definition.control.device, b.definition.control.code};
            auto control =
                std::lower_bound(controls.begin(), controls.end(), family,
                                 [](const auto& state, auto key)
                                 {
                                     return std::pair{state.device.kind, state.code} < key;
                                 });
            for (; control != controls.end() &&
                   std::pair{control->device.kind, control->code} == family;
                 ++control)
            {
                if ((b.definition.source && b.definition.source != control->source) ||
                    (b.definition.device && b.definition.device != control->device.id) ||
                    (control->claim && control->claim != context.id))
                {
                    continue;
                }

                if (b.definition.consume)
                {
                    control->claim = context.id;
                }

                if (context.activation == activation_policy::require_neutral &&
                    control->neutral < context.activated)
                {
                    continue;
                }

                auto value = b.definition.modifier ? b.definition.modifier->apply(control->value)
                                                   : control->value;
                if (!value || !valid_value(*value))
                {
                    return input_status::processor_failure;
                }

                if (a.type == value_type::button)
                {
                    a.sum.x = std::max(a.sum.x, std::max(std::abs(value->x), std::abs(value->y)));
                }
                else
                {
                    if (!add(a.sum.x, value->x) ||
                        (a.type == value_type::axis2d && !add(a.sum.y, value->y)))
                    {
                        return input_status::processor_failure;
                    }
                }
            }
        }
    }

    return input_status::ok;
}

/// @brief Publish each sample's ordered phases only after the entire action set is valid.
input_status input_system::impl::recompute(bool cancelled)
{
    if (const auto error = aggregate(); error != input_status::ok)
    {
        return error;
    }

    transitions.clear();
    for (auto& a : actions)
    {
        if (a.winner && a.modifier)
        {
            const auto value = a.modifier->apply(a.sum);
            if (!value || !valid_value(*value))
            {
                return input_status::processor_failure;
            }

            a.sum = *value;
        }

        if (a.type == value_type::button)
        {
            a.sum = {std::max(std::abs(a.sum.x), std::abs(a.sum.y)) >= 0.5F ? 1.F : 0.F, 0};
        }

        if (a.type == value_type::axis1d)
        {
            a.sum.y = 0;
        }

        if (const auto error = transition(a, cancelled); error != input_status::ok)
        {
            return error;
        }
    }

    if (const auto error = callback_budget(transitions.size()); error != input_status::ok)
    {
        return error;
    }

    for (const auto& phase : transitions)
    {
        ++stats.callbacks;
        const guard delivery{delivering};
        if (const auto error = listener->on_action(phase); error != input_status::ok)
        {
            return error;
        }
    }

    return input_status::ok;
}
} // namespace atlas::input
