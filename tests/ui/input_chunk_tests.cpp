/** @file @brief Incremental cross-view routing retains stage order and cumulative frame limits. */
#include "input_test_support.hpp"

namespace atlas::ui::tests
{
/// @brief Ordered cross-view packets do not duplicate system callbacks or bypass stage order.
TEST_F(input_fixture, RoutedChunksBroadcastProcessInputOnlyOnce)
{
    const auto node = tree.create();
    input.bind(node, handler);
    begin();
    const input_event event{input_kind::pointer_move, {2, 2}};
    EXPECT_EQ(input.process_more({&event, 1}).code, frame_errc::invalid_state);
    input.process({});
    input.process_more({&event, 1});
    input.process_more({&event, 1});
    EXPECT_EQ(count(event_kind::process_input), 1U);
    EXPECT_EQ(input.statistics().events, 2U);
    input.tick();
    EXPECT_EQ(input.process_more({&event, 1}).code, frame_errc::invalid_state);
    input.late_tick();
    input.end_frame();
    tree.apply(tree.commands().seal());
}

/// @brief Chunking cannot bypass frame limits or deliver a malformed replay prefix.
TEST_F(input_fixture, RoutedChunksShareEventBudgetAndRejectInvalidPacketsBeforeCallbacks)
{
    const auto node = tree.create();
    input.bind(node, handler);
    begin();
    std::vector<input_event> events(256);
    input.process(events);
    EXPECT_EQ(input.process_more(std::span{events}.first(1)).code, frame_errc::capacity_exceeded);
    EXPECT_EQ(input.statistics().events, 256U);
    finish();
    begin(2);
    input.process({});
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Deliberate corrupt replay.
    events.front().kind = static_cast<input_kind>(255);
    const auto before = handler->events.size();
    EXPECT_EQ(input.process_more(std::span{events}.first(1)).code, frame_errc::invalid_request);
    EXPECT_EQ(handler->events.size(), before);
    finish();
}
} // namespace atlas::ui::tests
