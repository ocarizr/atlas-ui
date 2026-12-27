/** @file @brief Committed Unicode text edits remain bounded and cancel without touching assets. */
#include "input_test_support.hpp"
#include <atlas/input/text_entry.hpp>
#include <gtest/gtest.h>

/// @brief Accept multiline paste without splitting UTF-8 scalars during editing.
TEST(multiline_text_entry, accepts_line_breaks_and_preserves_scalar_editing)
{
    auto draft = atlas::input::text_entry::bounded<128>(atlas::input::text_lines::multiple);
    ASSERT_EQ(draft.begin("first\n\u0646"), atlas::input::text_status::ok);
    EXPECT_TRUE(draft.append(U'\n'));
    EXPECT_TRUE(draft.replace_selection("another\r\nlast"));
    EXPECT_EQ(draft.value(), "first\n\u0646\nanother\nlast");
    draft.move(atlas::input::text_motion::start);
    draft.select_all();
    EXPECT_TRUE(draft.replace_selection("\u65e5\n"));
    EXPECT_EQ(draft.caret(), 4U);
    draft.backspace();
    EXPECT_EQ(draft.value(), "\u65e5");
}

namespace atlas::input::tests
{
/// @brief Append whole Unicode scalars and remove an entire UTF-8 scalar with backspace.
TEST(text_entry, UnicodeAndBackspaceAreScalarSafe)
{
    auto text = text_entry::bounded<8>();
    ASSERT_EQ(text.begin("A"), text_status::ok);
    EXPECT_TRUE(text.append(U'\u00e9'));
    EXPECT_TRUE(text.append(U'\U0001f600'));
    EXPECT_EQ(text.value(), "A\xc3\xa9\xf0\x9f\x98\x80");
    text.backspace();
    EXPECT_EQ(text.value(), "A\xc3\xa9");
    EXPECT_FALSE(text.append(0xd800));
    EXPECT_FALSE(text.append(U'\n'));
}

/// @brief Overflow preserves the prior value instead of truncating a multibyte scalar.
TEST(text_entry, OverflowDoesNotPartiallyAppend)
{
    auto text = text_entry::bounded<3>();
    ASSERT_EQ(text.begin("ab"), text_status::ok);
    EXPECT_FALSE(text.append(U'\u00e9'));
    EXPECT_EQ(text.value(), "ab");
    EXPECT_EQ(text.begin("long"), text_status::capacity_exceeded);
    EXPECT_EQ(text.value(), "ab");
}

/// @brief A rejected initial value or policy change never exposes a partial replacement.
TEST(text_entry, FailedBeginPreservesSelectionCapacityAndLinePolicy)
{
    auto text = text_entry::bounded<3>();
    ASSERT_EQ(text.begin("abc"), text_status::ok);
    text.move(text_motion::left, true);
    EXPECT_EQ(text.begin("", 0, text_lines::multiple), text_status::invalid_capacity);
    EXPECT_EQ(text.begin("x\xc3", 12, text_lines::multiple), text_status::invalid_utf8);
    EXPECT_EQ(text.begin("\xc0\x80"), text_status::invalid_utf8);
    EXPECT_EQ(text.begin("\xed\xa0\x80"), text_status::invalid_utf8);
    EXPECT_EQ(text.begin("a\nb"), text_status::invalid_control);
    EXPECT_EQ(text.value(), "abc");
    EXPECT_EQ(text.selection(), "c");
    EXPECT_EQ(text.caret(), 2U);
    EXPECT_FALSE(text.replace_selection("xx"));
    EXPECT_FALSE(text.append(U'\n'));
    ASSERT_EQ(text.begin("one\r\ntwo", 8, text_lines::multiple), text_status::ok);
    EXPECT_EQ(text.value(), "one\ntwo");
    text.clear();
    EXPECT_TRUE(text.value().empty());
    EXPECT_TRUE(text.selection().empty());
    EXPECT_EQ(text.caret(), 0U);
    EXPECT_TRUE(text.append(U'\n'));
}

/// @brief Replace a selected Unicode scalar without touching adjoining UTF-8 bytes.
TEST(text_entry, CaretSelectionAndPastePreserveCompleteScalars)
{
    auto text = text_entry::bounded<8>();
    ASSERT_EQ(text.begin("A\xc3\xa9"
                         "B"),
              text_status::ok);
    text.move(text_motion::left);
    text.move(text_motion::left, true);
    EXPECT_EQ(text.selection(), "\xc3\xa9");
    EXPECT_TRUE(text.replace_selection("\xf0\x9f\x98\x80"));
    EXPECT_EQ(text.value(), "A\xf0\x9f\x98\x80"
                            "B");
    EXPECT_EQ(text.caret(), 5U);
    text.erase();
    EXPECT_EQ(text.value(), "A\xf0\x9f\x98\x80");
    text.backspace();
    EXPECT_EQ(text.value(), "A");
}

/// @brief Failed clipboard text changes neither the draft nor the selection.
TEST(text_entry, InvalidPastePreservesSelectedDraft)
{
    auto text = text_entry::bounded<3>();
    ASSERT_EQ(text.begin("abc"), text_status::ok);
    text.select_all();
    EXPECT_FALSE(text.replace_selection("a\nb"));
    EXPECT_FALSE(text.replace_selection("abcd"));
    EXPECT_FALSE(text.replace_selection("\xc3"));
    EXPECT_EQ(text.selection(), "abc");
    EXPECT_TRUE(text.append(U'z'));
    EXPECT_EQ(text.value(), "z");
}

/// @brief Committed text cannot accidentally activate or latch a matching physical-key binding.
TEST(text_entry, CommittedTextDoesNotBecomeAnActionControl)
{
    input_system system;
    ASSERT_EQ(system.define_action({1, "physical"}), input_status::ok);
    const std::array bindings{binding{1, {device_kind::keyboard, 65}}};
    ASSERT_EQ(system.define_context({1, "keys", 0, true, activation_policy::allow_held, bindings}),
              input_status::ok);
    recorder listener;
    const event text{.kind = event_kind::text_input,
                     .device = {1, device_kind::keyboard},
                     .control = 65,
                     .value = {1, 0}};
    ASSERT_EQ(system.dispatch(1, 0, {&text, 1}, listener), input_status::ok);
    EXPECT_EQ(listener.raw.size(), 1);
    EXPECT_TRUE(listener.actions.empty());
    ASSERT_EQ(system.dispatch(2, 1, {}, listener), input_status::ok);
    EXPECT_TRUE(listener.actions.empty());
}
} // namespace atlas::input::tests
