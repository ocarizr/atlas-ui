/** @file @brief Checked source/device/control state and whole-batch admission simulation. */
#include "input_state.hpp"

namespace atlas::input
{
namespace
{
/// @brief Primary sort groups controls so each binding visits only matching device instances.
auto control_key(const control_record& value)
{
    return std::tuple{value.device.kind, value.code, value.source, value.device.id};
}
} // namespace

/// @brief The same bounded kernel validates scratch and updates admitted state.
input_status input_system::impl::apply_to(const event& value, input_list<control_record>& states,
                                          input_list<device_record>& instances)
{
    if (value.kind == event_kind::text_input)
    {
        return input_status::ok;
    }

    const auto source_matches = [&](std::uint64_t source)
    {
        return !value.source || value.source == source;
    };
    if (value.kind == event_kind::focus_lost || value.kind == event_kind::source_reset)
    {
        states.erase_if(
            [&](const auto& c)
            {
                return source_matches(c.source);
            });
        instances.erase_if(
            [&](const auto& d)
            {
                return source_matches(d.source);
            });
        return input_status::ok;
    }

    if (value.kind == event_kind::device_disconnected || value.kind == event_kind::pointer_cancel)
    {
        states.erase_if(
            [&](const auto& c)
            {
                return c.source == value.source && c.device.id == value.device.id;
            });
        if (value.kind == event_kind::device_disconnected)
        {
            instances.erase_if(
                [&](const auto& d)
                {
                    return d.source == value.source && d.device.id == value.device.id;
                });
        }

        return input_status::ok;
    }

    if (value.kind == event_kind::pointer_leave)
    {
        return input_status::ok;
    }

    auto device =
        std::find_if(instances.begin(), instances.end(),
                     [&](const auto& d)
                     {
                         return d.source == value.source && d.device.id == value.device.id;
                     });
    if (device != instances.end() && device->device.kind != value.device.kind)
    {
        return input_status::invalid_event;
    }

    if (device == instances.end())
    {
        if (instances.size() == limits.max_devices)
        {
            return input_status::device_capacity;
        }

        instances.push_back({value.source, value.device});
    }

    if (value.kind == event_kind::device_connected || value.kind == event_kind::pointer_scroll)
    {
        return input_status::ok;
    }

    control_record sample{value.source, value.device, value.control, value.value, epoch};
    const auto it = std::lower_bound(states.begin(), states.end(), sample,
                                     [](const auto& a, const auto& b)
                                     {
                                         return control_key(a) < control_key(b);
                                     });
    if (it == states.end() || control_key(*it) != control_key(sample))
    {
        if (states.size() == limits.max_controls)
        {
            return input_status::control_capacity;
        }

        states.insert(it, sample);
    }
    else
    {
        it->value = value.value;
        if (value.value == input_value{})
        {
            it->neutral = epoch;
        }
    }

    return input_status::ok;
}

/// @brief Invalid metadata/capacity never reaches a raw or semantic callback.
input_status input_system::impl::preflight(std::span<const event> values)
{
    scratch_controls.copy_from(controls);
    scratch_devices.copy_from(devices);
    for (const auto& value : values)
    {
        if (!valid_value(value.value) || !valid_value(value.position) ||
            value.kind > event_kind::text_input || value.device.kind > device_kind::gamepad)
        {
            return input_status::invalid_event;
        }

        if (value.kind == event_kind::text_input &&
            (value.device.kind != device_kind::keyboard || value.control < 0x20 ||
             (value.control >= 0x7f && value.control <= 0x9f) || value.control > 0x10ffff ||
             (value.control >= 0xd800 && value.control <= 0xdfff)))
        {
            return input_status::invalid_event;
        }

        const bool reset =
            value.kind == event_kind::focus_lost || value.kind == event_kind::source_reset;
        if (!reset && !value.device.id)
        {
            return input_status::invalid_event;
        }

        if ((value.kind == event_kind::control_changed ||
             value.kind == event_kind::pointer_motion) &&
            !value.control)
        {
            return input_status::invalid_event;
        }

        if ((value.kind == event_kind::pointer_motion || value.kind == event_kind::pointer_cancel ||
             value.kind == event_kind::pointer_leave || value.kind == event_kind::pointer_scroll) &&
            value.device.kind != device_kind::pointer)
        {
            return input_status::invalid_event;
        }

        if (value.kind == event_kind::pointer_motion && value.control != pointer_control::position)
        {
            return input_status::invalid_event;
        }

        if (const auto error = apply_to(value, scratch_controls, scratch_devices);
            error != input_status::ok)
        {
            return error;
        }
    }

    return input_status::ok;
}

/// @brief Neutral epochs advance with admitted event order, never repeat-key arrival timing.
input_status input_system::impl::apply(const event& value)
{
    ++epoch;
    return apply_to(value, controls, devices);
}
} // namespace atlas::input
