/** @file @brief Bounded application bridge from reusable input actions to UI routing. */
#pragma once
#include <atlas/input/key.hpp>
#include <atlas/ui/input_session.hpp>

namespace atlas::application
{
/// @brief One owner-dispatch recording; overflow is explicit rather than silently dropping
/// releases.
class ui_input_batch final : public input::input_listener
{
  public:
    explicit ui_input_batch(std::pmr::memory_resource* memory)
        : events_(memory ? memory : std::pmr::new_delete_resource())
    {
        events_.reserve(4096);
    } ///< Reserve bounded reusable bridge metadata at application composition.

    void clear() noexcept
    {
        events_.clear();
    } ///< Begin the next owner-dispatch recording.

    /// @brief Translate a complete physical batch into logical coordinates or return no packets.
    [[nodiscard]] input::input_status collect(std::span<const input::event> events,
                                              float density) noexcept
    {
        clear();
        for (auto event : events)
        {
            if (event.device.kind == input::device_kind::pointer)
            {
                event.position.x /= density;
                event.position.y /= density;
                if (event.kind == input::event_kind::pointer_motion)
                {
                    event.value.x /= density;
                    event.value.y /= density;
                }
            }

            const auto status = on_input(event);
            if (status != input::input_status::ok)
            {
                clear();
                return status;
            }
        }

        return input::input_status::ok;
    }

    [[nodiscard]] input::input_status on_input(const input::event& event) noexcept override
    {
        ui::input_event packet;
        switch (event.kind)
        {
            case input::event_kind::text_input:
                packet.kind = ui::input_kind::text_input;
                packet.key = event.control;
                break;
            case input::event_kind::pointer_scroll:
                packet.kind = ui::input_kind::pointer_scroll;
                packet.position = {event.position.x, event.position.y};
                packet.scroll = {event.value.x, event.value.y};
                break;
            case input::event_kind::pointer_motion:
                packet.kind = ui::input_kind::pointer_move;
                packet.position = {event.value.x, event.value.y};
                break;
            case input::event_kind::control_changed:
                if (event.device.kind == input::device_kind::keyboard)
                {
                    packet.kind =
                        event.value.x != 0 ? ui::input_kind::key_down : ui::input_kind::key_up;
                    packet.key = event.control;
                }
                else if (event.device.kind == input::device_kind::pointer &&
                         event.control == input::pointer_control::primary)
                {
                    packet.kind = event.value.x != 0 ? ui::input_kind::pointer_down
                                                     : ui::input_kind::pointer_up;
                    packet.position = {event.position.x, event.position.y};
                }
                else
                {
                    return input::input_status::ok;
                }
                break;
            case input::event_kind::pointer_cancel:
                packet.kind = ui::input_kind::pointer_cancel;
                break;
            case input::event_kind::pointer_leave:
                packet.kind = ui::input_kind::pointer_leave;
                break;
            case input::event_kind::focus_lost:
            case input::event_kind::source_reset:
                packet.kind = ui::input_kind::window_blur;
                break;
            default:
                return input::input_status::ok;
        }

        return append(packet);
    } ///< Physical samples preserve order alongside semantic action callbacks.

    [[nodiscard]] input::input_status on_action(const input::action_event& event) noexcept override
    {
        ui::input_event packet;
        packet.kind = ui::input_kind::action;
        packet.action = event;
        return append(packet);
    } ///< UI receives action identity/value without a device-code dependency.

    /// @brief Borrow normalized packets only during this owner dispatch.
    std::span<const ui::input_event> values() const
    {
        return events_;
    }

  private:
    input::input_status append(ui::input_event event) noexcept
    {
        if (events_.size() == 4096)
        {
            return input::input_status::callback_capacity;
        }

        events_.push_back(event);
        return input::input_status::ok;
    } ///< Never overwrite a release or semantic cancellation.

    std::pmr::vector<ui::input_event> events_; ///< Reserved bounded bridge storage.
};
} // namespace atlas::application
