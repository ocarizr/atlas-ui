/** @file @brief Shared input semantics for vertical lists and generated virtual entries. */
#include <atlas/input/key.hpp>
#include <atlas/ui/virtual_navigation.hpp>
#include <gtest/gtest.h>
#include <ostream>

namespace atlas::ui::tests
{
namespace
{
/// @brief Describe only the packet fields relevant to logical movement.
struct navigation_case
{
    const char* name;                            ///< Stable test identifier.
    virtual_direction expected;                  ///< Logical operation before source lookup.
    event_kind kind;                             ///< Only key presses and action packets can move.
    input::key key = input::key::unknown;        ///< Portable keyboard identifier.
    std::optional<input::action_event> action{}; ///< Optional semantic payload.
    scroll_navigation_actions actions{11, 12, 13, 14}; ///< Explicit nonzero bindings.
};

/// @brief Keep discovery and failure reports independent of pointer values and padding.
std::ostream& operator<<(std::ostream& out, const navigation_case& packet)
{
    return out << packet.name;
}

/// @brief Exercise the same resolver independently of physical focus or row lifetime.
class virtual_navigation_input : public testing::TestWithParam<navigation_case>
{
};

/// @brief Unmapped payloads, unrelated events and intermediate phases leave navigation idle.
TEST_P(virtual_navigation_input, resolves_logical_direction)
{
    const auto& packet = GetParam();
    routed_event event{};
    event.kind = packet.kind;
    event.key = static_cast<std::uint32_t>(packet.key);
    event.action = packet.action;
    EXPECT_EQ(resolve_virtual_direction(event, packet.actions), packet.expected);
}

/// @brief Build semantic packets without any device or input session.
constexpr input::action_event action(input::action_id id,
                                     input::action_phase phase = input::action_phase::performed)
{
    return {.action = id, .phase = phase};
}

/// @brief Cover each binding and reject malformed packets before they can select a row.
constexpr navigation_case cases[]{
    {"up", virtual_direction::previous, event_kind::key_down, input::key::up},
    {"down", virtual_direction::next, event_kind::key_down, input::key::down},
    {"home", virtual_direction::first, event_kind::key_down, input::key::home},
    {"end", virtual_direction::last, event_kind::key_down, input::key::end},
    {"release", virtual_direction::none, event_kind::key_up, input::key::up},
    {"horizontal", virtual_direction::none, event_kind::key_down, input::key::right},
    {"previous", virtual_direction::previous, event_kind::action, {}, action(11)},
    {"next", virtual_direction::next, event_kind::action, {}, action(12)},
    {"first", virtual_direction::first, event_kind::action, {}, action(13)},
    {"last", virtual_direction::last, event_kind::action, {}, action(14)},
    {"started",
     virtual_direction::none,
     event_kind::action,
     {},
     action(11, input::action_phase::started)},
    {"ongoing",
     virtual_direction::none,
     event_kind::action,
     {},
     action(12, input::action_phase::ongoing)},
    {"completed",
     virtual_direction::none,
     event_kind::action,
     {},
     action(13, input::action_phase::completed)},
    {"cancelled",
     virtual_direction::none,
     event_kind::action,
     {},
     action(14, input::action_phase::cancelled)},
    {"zero", virtual_direction::none, event_kind::action, {}, action(0), {}},
    {"unknown", virtual_direction::none, event_kind::action, {}, action(99)},
    {"missing", virtual_direction::none, event_kind::action},
    {"unrelated", virtual_direction::none, event_kind::activate, input::key::up, action(11)},
};

INSTANTIATE_TEST_SUITE_P(vertical_lists, virtual_navigation_input, testing::ValuesIn(cases),
                         [](const testing::TestParamInfo<navigation_case>& info)
                         {
                             return info.param.name;
                         });
} // namespace
} // namespace atlas::ui::tests
