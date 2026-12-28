/** @file @brief Noexcept normalization of Win32 messages into bounded owner packets. */
#include "win32_input.hpp"

namespace atlas::input::detail
{
namespace
{
/// @brief Semantic identifiers deliberately differ from native navigation-key constants.
key semantic_key(WPARAM native_key) noexcept
{
    static constexpr std::array letters{
        key::a, key::b, key::c, key::d, key::e, key::f, key::g, key::h, key::i,
        key::j, key::k, key::l, key::m, key::n, key::o, key::p, key::q, key::r,
        key::s, key::t, key::u, key::v, key::w, key::x, key::y, key::z,
    };
    static constexpr std::array digits{
        key::digit_0, key::digit_1, key::digit_2, key::digit_3, key::digit_4,
        key::digit_5, key::digit_6, key::digit_7, key::digit_8, key::digit_9,
    };
    if (native_key >= 'A' && native_key <= 'Z')
    {
        return letters[native_key - 'A'];
    }

    if (native_key >= '0' && native_key <= '9')
    {
        return digits[native_key - '0'];
    }

    switch (native_key)
    {
        case VK_SHIFT:
        case VK_LSHIFT:
        case VK_RSHIFT:
            return key::shift;
        case VK_CONTROL:
        case VK_LCONTROL:
        case VK_RCONTROL:
            return key::control;
        case VK_TAB:
            return key::tab;
        case VK_RETURN:
            return key::enter;
        case VK_ESCAPE:
            return key::escape;
        case VK_SPACE:
            return key::space;
        case VK_LEFT:
            return key::left;
        case VK_RIGHT:
            return key::right;
        case VK_UP:
            return key::up;
        case VK_DOWN:
            return key::down;
        case VK_HOME:
            return key::home;
        case VK_END:
            return key::end;
        case VK_BACK:
            return key::backspace;
        case VK_DELETE:
            return key::erase;
        default:
            return key::unknown;
    }
}

/// @brief Combine committed UTF-16 units without dispatching callbacks or allocating storage.
void collect_text(native_input_state& state, std::uint32_t unit) noexcept
{
    if (unit >= 0xd800 && unit <= 0xdbff)
    {
        state.high_surrogate = unit;
        return;
    }

    auto scalar = unit;
    if (unit >= 0xdc00 && unit <= 0xdfff)
    {
        if (!state.high_surrogate)
        {
            return;
        }

        scalar = 0x10000 + ((state.high_surrogate - 0xd800) << 10) + (unit - 0xdc00);
    }

    state.high_surrogate = 0;
    if (scalar >= 0x20 && scalar <= 0x10ffff && !(scalar >= 0x7f && scalar <= 0x9f))
    {
        (void)state.buffer.try_push({event_kind::text_input, {1, device_kind::keyboard}, scalar});
    }
}

/// @brief Keep the primary capture lifecycle independent of secondary context input.
void collect_pointer(native_input_state& state, const native_input_message& packet) noexcept
{
    const auto [handle, message, native_key, data] = packet;
    auto& queue = state.buffer;
    if (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP)
    {
        const input_value position{static_cast<float>(static_cast<std::int16_t>(LOWORD(data))),
                                   static_cast<float>(static_cast<std::int16_t>(HIWORD(data)))};
        (void)queue.try_push({event_kind::control_changed,
                              {2, device_kind::pointer},
                              pointer_control::secondary,
                              {message == WM_RBUTTONDOWN ? 1.F : 0.F, 0},
                              0,
                              position});
        return;
    }

    const input_value position{static_cast<float>(static_cast<std::int16_t>(LOWORD(data))),
                               static_cast<float>(static_cast<std::int16_t>(HIWORD(data)))};
    const bool motion = message == WM_MOUSEMOVE;
    const auto kind = motion ? event_kind::pointer_motion : event_kind::control_changed;
    const auto control = motion ? pointer_control::position : pointer_control::primary;
    const auto value = motion ? position : input_value{message == WM_LBUTTONDOWN ? 1.F : 0.F, 0};
    (void)queue.try_push({kind, {2, device_kind::pointer}, control, value, 0, position});
    if (message == WM_MOUSEMOVE && !state.tracking)
    {
        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, handle, 0};
        state.tracking = TrackMouseEvent(&tracking) != 0;
    }

    if (message == WM_LBUTTONDOWN)
    {
        SetCapture(handle);
    }

    if (message == WM_LBUTTONUP && GetCapture() == handle)
    {
        ReleaseCapture();
    }
}

} // namespace

/// @brief OS callbacks never allocate, wait for jobs or invoke UI/Lua handlers.
bool collect_input(native_input_state& state, const native_input_message& packet) noexcept
{
    const auto [handle, message, native_key, data] = packet;
    auto& queue = state.buffer;
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL)
    {
        POINT point{static_cast<std::int16_t>(LOWORD(data)),
                    static_cast<std::int16_t>(HIWORD(data))};
        if (!ScreenToClient(handle, &point))
        {
            return true;
        }

        const auto notches =
            static_cast<float>(static_cast<std::int16_t>(HIWORD(native_key))) / WHEEL_DELTA;
        const input_value value =
            message == WM_MOUSEHWHEEL ? input_value{notches, 0} : input_value{0, -notches};
        (void)queue.try_push({event_kind::pointer_scroll,
                              {2, device_kind::pointer},
                              pointer_control::wheel,
                              value,
                              0,
                              {static_cast<float>(point.x), static_cast<float>(point.y)}});
        return true;
    }

    if (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONUP ||
        message == WM_RBUTTONDOWN || message == WM_RBUTTONUP)
    {
        collect_pointer(state, packet);
        return true;
    }

    if (message == WM_IME_STARTCOMPOSITION || message == WM_IME_ENDCOMPOSITION)
    {
        state.composing = message == WM_IME_STARTCOMPOSITION;
        return false;
    }

    if (state.composing && message == WM_KEYDOWN && native_key != VK_SHIFT &&
        native_key != VK_CONTROL)
    {
        return false;
    }

    if (message == WM_CHAR)
    {
        collect_text(state, static_cast<std::uint32_t>(native_key));
        return true;
    }

    if (message == WM_KEYDOWN || message == WM_KEYUP)
    {
        const auto normalized = semantic_key(native_key);
        if (normalized != key::unknown)
        {
            (void)queue.try_push({event_kind::control_changed,
                                  {1, device_kind::keyboard},
                                  static_cast<std::uint32_t>(normalized),
                                  {message == WM_KEYDOWN ? 1.F : 0.F, 0}});
        }

        return true;
    }

    if (message == WM_MOUSELEAVE)
    {
        state.tracking = false;
        (void)queue.try_push({event_kind::pointer_leave, {2, device_kind::pointer}});
        return true;
    }

    if (message == WM_CAPTURECHANGED)
    {
        (void)queue.try_push({event_kind::pointer_cancel, {2, device_kind::pointer}});
    }

    if (message == WM_KILLFOCUS || message == WM_CLOSE)
    {
        state.composing = false;
        state.high_surrogate = 0;
        (void)queue.try_push({event_kind::focus_lost});
        if (GetCapture() == handle)
        {
            ReleaseCapture();
        }
    }

    return false;
}
} // namespace atlas::input::detail
