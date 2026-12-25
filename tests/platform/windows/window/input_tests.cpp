/** @file @brief Native messages produce bounded portable primary-pointer and keyboard packets. */
#include <Windows.h>
#include <atlas/input/key.hpp>
#include <atlas/window/window.hpp>
#include <gtest/gtest.h>
#include <thread>

namespace atlas::window::tests
{
namespace
{
/// @brief Keep multiple bounded native recordings off the test runner's stack.
std::unique_ptr<input::event_batch> drain(window& target)
{
    auto batch = std::make_unique<input::event_batch>();
    const auto input = target.take_input();
    if (const auto* value = input.value_if())
    {
        *batch = *value;
    }
    else
    {
        ADD_FAILURE() << "Owner could not drain input";
    }

    return batch;
}
} // namespace

/// @brief A rejected drain must not consume the owner's queued text.
TEST(native_input_test, foreign_drain_preserves_pending_input)
{
    window target{{"Owner input fixture", 160, 90, false}};
    ASSERT_TRUE(target.valid());
    const auto handle = FindWindowW(L"atlas_presentation_window", L"Owner input fixture");
    ASSERT_NE(handle, nullptr);
    SendMessageW(handle, WM_CHAR, 'A', 0);
    std::jthread foreign{[&target]
                         {
                             const auto batch = target.take_input();
                             ASSERT_NE(batch.error_if(), nullptr);
                             EXPECT_EQ(batch.error_if()->code, window_errc::wrong_thread);
                         }};
    foreign.join();
    const auto batch = drain(target);
    ASSERT_EQ(batch->count, 1U);
    EXPECT_EQ(batch->events[0].kind, input::event_kind::text_input);
    EXPECT_EQ(batch->events[0].control, 65U);
}

/// @brief Committed UTF-16 message pairs become one scalar, never two surrogate key events.
TEST(native_input_test, CommittedTextCombinesSurrogatesAndResetsOnBlur)
{
    const auto title = "Text replay fixture " + std::to_string(GetCurrentProcessId());
    window target{{title, 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const std::wstring wide{title.begin(), title.end()};
    const auto handle = FindWindowW(L"atlas_presentation_window", wide.c_str());
    ASSERT_NE(handle, nullptr);
    SendMessageW(handle, WM_CHAR, 0xd83d, 0);
    EXPECT_TRUE(drain(target)->values().empty());
    SendMessageW(handle, WM_CHAR, 0xde00, 0);
    auto batch = drain(target);
    ASSERT_EQ(batch->count, 1);
    EXPECT_EQ(batch->events[0].kind, input::event_kind::text_input);
    EXPECT_EQ(batch->events[0].control, 0x1f600U);
    SendMessageW(handle, WM_CHAR, 0xd83d, 0);
    SendMessageW(handle, WM_KILLFOCUS, 0, 0);
    (void)drain(target);
    SendMessageW(handle, WM_CHAR, 0xde00, 0);
    EXPECT_TRUE(drain(target)->values().empty());
    SendMessageW(handle, WM_CHAR, 0xe9, 0);
    batch = drain(target);
    ASSERT_EQ(batch->count, 1);
    EXPECT_EQ(batch->events[0].control, 0xe9U);
}

/// @brief Native wheel deltas become signed notches with client-space pointer coordinates.
TEST(native_input_test, NormalizesWheelAxesAndScreenCoordinates)
{
    window target{{"Wheel replay fixture", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const auto handle = FindWindowW(L"atlas_presentation_window", L"Wheel replay fixture");
    ASSERT_NE(handle, nullptr);
    POINT point{13, 17};
    ASSERT_TRUE(ClientToScreen(handle, &point));
    const auto position = MAKELPARAM(static_cast<WORD>(point.x), static_cast<WORD>(point.y));
    SendMessageW(handle, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA / 2), position);
    SendMessageW(handle, WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), position);
    const auto batch = drain(target);
    ASSERT_EQ(batch->count, 2U);
    EXPECT_EQ(batch->events[0].kind, input::event_kind::pointer_scroll);
    EXPECT_EQ(batch->events[0].value, (input::input_value{0, -0.5f}));
    EXPECT_EQ(batch->events[0].position, (input::input_value{13, 17}));
    EXPECT_EQ(batch->events[1].value, (input::input_value{1, 0}));
}

/// @brief Hidden windows allow deterministic message replay without injecting user input.
TEST(native_input_test, ReplaysSignedPointerAndSemanticKeysInMessageOrder)
{
    window target{{"Input replay fixture", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const auto handle = FindWindowW(L"atlas_presentation_window", L"Input replay fixture");
    ASSERT_NE(handle, nullptr);
    SendMessageW(handle, WM_MOUSEMOVE, 0, MAKELPARAM(static_cast<WORD>(-5), 12));
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(handle, WM_KEYUP, VK_RETURN, 0);
    const auto batch = drain(target);
    ASSERT_EQ(batch->values().size(), 3);
    EXPECT_EQ(batch->values()[0].kind, input::event_kind::pointer_motion);
    EXPECT_EQ(batch->values()[0].value.x, -5);
    EXPECT_EQ(batch->values()[0].value.y, 12);
    EXPECT_EQ(batch->values()[1].control, static_cast<std::uint32_t>(input::key::enter));
    EXPECT_EQ(batch->values()[2].kind, input::event_kind::control_changed);
    EXPECT_TRUE(drain(target)->values().empty());
}

/// @brief Overflow fails safe with an explicit reset instead of losing a release silently.
TEST(native_input_test, OverflowPublishesOneResetAndRecoversAtTheNextDrain)
{
    window target{{"Input overflow fixture", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const auto handle = FindWindowW(L"atlas_presentation_window", L"Input overflow fixture");
    ASSERT_NE(handle, nullptr);
    for (unsigned i = 0; i < 300; ++i)
    {
        SendMessageW(handle, WM_KEYDOWN, VK_SPACE, 0);
    }

    const auto batch = drain(target);
    EXPECT_TRUE(batch->overflow);
    ASSERT_EQ(batch->values().size(), 1);
    EXPECT_EQ(batch->values()[0].kind, input::event_kind::source_reset);
    SendMessageW(handle, WM_KEYUP, VK_SPACE, 0);
    const auto next = drain(target);
    EXPECT_FALSE(next->overflow);
    ASSERT_EQ(next->values().size(), 1);
    EXPECT_EQ(next->values()[0].kind, input::event_kind::control_changed);
}

/// @brief Letter/digit identifiers and navigation identifiers do not leak native virtual keys.
TEST(native_input_test, MapsLettersDigitsAndNavigationToPortableIdentifiers)
{
    window target{{"Semantic keys fixture", 80, 60, false}};
    ASSERT_TRUE(target.valid());
    const auto handle = FindWindowW(L"atlas_presentation_window", L"Semantic keys fixture");
    ASSERT_NE(handle, nullptr);
    const std::array cases{std::pair<WPARAM, input::key>{'A', input::key::a},
                           std::pair<WPARAM, input::key>{'9', input::key::digit_9},
                           std::pair<WPARAM, input::key>{VK_LEFT, input::key::left},
                           std::pair<WPARAM, input::key>{VK_SHIFT, input::key::shift},
                           std::pair<WPARAM, input::key>{VK_LSHIFT, input::key::shift},
                           std::pair<WPARAM, input::key>{VK_RSHIFT, input::key::shift},
                           std::pair<WPARAM, input::key>{VK_CONTROL, input::key::control},
                           std::pair<WPARAM, input::key>{VK_LCONTROL, input::key::control},
                           std::pair<WPARAM, input::key>{VK_RCONTROL, input::key::control}};
    for (const auto& [key, expected] : cases)
    {
        SendMessageW(handle, WM_KEYDOWN, key, 0);
        const auto batch = drain(target);
        ASSERT_EQ(batch->values().size(), 1);
        EXPECT_EQ(batch->values()[0].control, static_cast<std::uint32_t>(expected));
    }

    SendMessageW(handle, WM_CAPTURECHANGED, 0, 0);
    SendMessageW(handle, WM_KILLFOCUS, 0, 0);
    const auto reset = drain(target);
    ASSERT_EQ(reset->values().size(), 2);
    EXPECT_EQ(reset->values()[0].kind, input::event_kind::pointer_cancel);
    EXPECT_EQ(reset->values()[1].kind, input::event_kind::focus_lost);
}
} // namespace atlas::window::tests
