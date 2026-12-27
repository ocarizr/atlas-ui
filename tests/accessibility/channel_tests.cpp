/** @file @brief Portable semantic publication and request lifetime facts. */
#include <array>
#include <atlas/accessibility/channel.hpp>
#include <barrier>
#include <gtest/gtest.h>
#include <sstream>
#include <thread>

namespace atlas::accessibility::tests
{
/// @brief Check the precise rejection reason without dereferencing an absent error.
template <class T> void expect_failure(const channel_result<T>& outcome, channel_error expected)
{
    ASSERT_NE(outcome.error_if(), nullptr);
    EXPECT_EQ(*outcome.error_if(), expected);
}

/// @brief One independently owned semantic root and button per fact.
class channel_test : public ::testing::Test
{
  protected:
    node root{{0, 1, 1}, {}, role::group, "Menu"};           ///< Semantic parent.
    node button{{1, 1, 1}, root.id, role::button, "Resume"}; ///< Actionable child.
    channel output;                                          ///< Independent bounded endpoint.

    channel_result<void> publish()
    {
        button.focusable = true;
        button.invoke = true;
        return output.publish({root, button});
    } ///< Publish a valid initial view.
};

/// @brief Verify requests are queued without running application code.
TEST_F(channel_test, RequestsAreQueuedWithoutRunningApplicationCode)
{
    ASSERT_TRUE(publish().has_value());
    std::thread client(
        [&]
        {
            EXPECT_TRUE(output.request({button.id, action::invoke}));
        });
    client.join();
    const auto pending = output.take_requests();
    ASSERT_TRUE(pending.has_value());
    ASSERT_EQ(pending.value_if()->size(), 1);
    EXPECT_EQ(pending.value_if()->front().target, button.id);
}

/// @brief A request racing with a drain must appear once across two successive batches.
TEST_F(channel_test, ConcurrentAdmissionIsNeitherLostNorDuplicated)
{
    ASSERT_TRUE(publish().has_value());
    ASSERT_TRUE(output.request({button.id, action::focus}));
    std::barrier start{2};
    std::jthread client(
        [&]
        {
            start.arrive_and_wait();
            EXPECT_TRUE(output.request({button.id, action::invoke}));
        });
    start.arrive_and_wait();
    auto first = output.take_requests();
    client.join();
    const auto second = output.take_requests();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    auto& actions = *first.value_if();
    actions.insert(actions.end(), second.value_if()->begin(), second.value_if()->end());
    ASSERT_EQ(actions.size(), 2U);
    EXPECT_EQ(actions.front().operation, action::focus);
    EXPECT_EQ(actions.back().operation, action::invoke);
}

/// @brief Verify invalid publication preserves the previous snapshot.
TEST_F(channel_test, InvalidPublicationPreservesThePreviousSnapshot)
{
    ASSERT_TRUE(publish().has_value());
    const auto before = output.read();
    ASSERT_TRUE(output.request({button.id, action::invoke}));
    button.parent = button.id;
    expect_failure(output.publish({root, button}), channel_error::invalid_hierarchy);
    EXPECT_EQ(output.read(), before);
    const auto pending = output.take_requests();
    ASSERT_TRUE(pending.has_value());
    ASSERT_EQ(pending.value_if()->size(), 1);
    EXPECT_EQ(pending.value_if()->front().target, button.id);
}

/// @brief Verify recycled identities never receive old requests.
TEST_F(channel_test, RecycledIdentitiesNeverReceiveOldRequests)
{
    ASSERT_TRUE(publish().has_value());
    EXPECT_TRUE(output.request({button.id, action::invoke}));
    const auto old = button.id;
    ++button.id.generation;
    ASSERT_TRUE(publish().has_value());
    EXPECT_FALSE(output.request({old, action::invoke}));
    const auto pending = output.take_requests();
    ASSERT_TRUE(pending.has_value());
    EXPECT_TRUE(pending.value_if()->empty());
}

/// @brief Verify disabled controls remain readable without accepting actions.
TEST_F(channel_test, DisabledControlsRemainReadableWithoutAcceptingActions)
{
    button.enabled = false;
    ASSERT_TRUE(publish().has_value());
    ASSERT_EQ(output.read()->nodes().size(), 2);
    EXPECT_FALSE(output.request({button.id, action::invoke}));
}

/// @brief Verify close disconnects retained clients and cancels requests.
TEST_F(channel_test, CloseDisconnectsRetainedClientsAndCancelsRequests)
{
    ASSERT_TRUE(publish().has_value());
    auto retained = output.read();
    EXPECT_TRUE(output.request({button.id, action::focus}));
    ASSERT_TRUE(output.close().has_value());
    EXPECT_TRUE(output.close().has_value());
    EXPECT_EQ(retained->nodes().size(), 2);
    EXPECT_FALSE(output.read());
    EXPECT_FALSE(output.request({button.id, action::focus}));
    const auto pending = output.take_requests();
    ASSERT_TRUE(pending.has_value());
    EXPECT_TRUE(pending.value_if()->empty());
    expect_failure(output.publish({root}), channel_error::closed);
}

/// @brief Verify queue overflow does not drop an admitted request.
TEST_F(channel_test, QueueOverflowDoesNotDropAnAdmittedRequest)
{
    const auto created = channel::create({.max_requests = 1});
    ASSERT_TRUE(created.has_value());
    auto& limited = **created.value_if();
    button.focusable = true;
    ASSERT_TRUE(limited.publish({root, button}).has_value());
    EXPECT_TRUE(limited.request({button.id, action::focus}));
    EXPECT_FALSE(limited.request({button.id, action::focus}));
    const auto pending = limited.take_requests();
    ASSERT_TRUE(pending.has_value());
    EXPECT_EQ(pending.value_if()->size(), 1);
}

/// @brief Verify strings and hierarchy are bounded before publication.
TEST_F(channel_test, StringsAndHierarchyAreBoundedBeforePublication)
{
    const auto created = channel::create({.max_nodes = 1, .max_text_bytes = 3});
    ASSERT_TRUE(created.has_value());
    auto& limited = **created.value_if();
    expect_failure(limited.publish({root, button}), channel_error::node_limit);
    expect_failure(limited.publish({root}), channel_error::text_limit);
    root.name = std::string(1, '\0');
    expect_failure(output.publish({root}), channel_error::invalid_text);
}

/// @brief Verify mutation requires the owner thread.
TEST_F(channel_test, MutationRequiresTheOwnerThread)
{
    ASSERT_TRUE(publish().has_value());
    const auto before = output.read();
    ASSERT_TRUE(output.request({button.id, action::invoke}));
    std::thread client(
        [&]
        {
            expect_failure(output.publish({root}), channel_error::wrong_thread);
            expect_failure(output.take_requests(), channel_error::wrong_thread);
            expect_failure(output.close(), channel_error::wrong_thread);
        });
    client.join();
    EXPECT_EQ(output.read(), before);
    const auto pending = output.take_requests();
    ASSERT_TRUE(pending.has_value());
    ASSERT_EQ(pending.value_if()->size(), 1);
    EXPECT_EQ(pending.value_if()->front().target, button.id);
    EXPECT_TRUE(output.publish({root}).has_value());
}

/// @brief Invalid physical clipping cannot enter a published native hit-test snapshot.
TEST_F(channel_test, RejectsInvalidClipGeometry)
{
    ASSERT_TRUE(publish().has_value());
    const auto before = output.read();
    button.clipped = true;
    button.clip.width = -1;
    expect_failure(output.publish({root, button}), channel_error::invalid_bounds);
    EXPECT_EQ(output.read(), before);
}

/// @brief Sorted validation keeps semantic parent order independent of numeric slot order.
TEST_F(channel_test, ValidatesParentOrderRatherThanNumericIdentityOrder)
{
    root.id.index = 9;
    button.parent = root.id;
    ASSERT_TRUE(publish().has_value());
    EXPECT_EQ(output.read()->nodes().size(), 2);
    expect_failure(output.publish({button, root}), channel_error::invalid_hierarchy);
    expect_failure(output.publish({root, root}), channel_error::duplicate_identity);
}

/// @brief Numeric and focus errors retain distinct diagnostics and publish no tree.
TEST_F(channel_test, InvalidRangesAndFocusNeverReachReaders)
{
    button.number = 2;
    expect_failure(output.publish({root, button}), channel_error::invalid_range);
    button.number = 1;
    button.focused = true;
    expect_failure(output.publish({root, button}), channel_error::invalid_focus);
    EXPECT_FALSE(output.read());
}

/// @brief Rejected publications must retain the failure status in captured diagnostics.
TEST_F(channel_test, RejectedPublicationReportsFailure)
{
    const auto profile = std::make_shared<diagnostics::profiler>();
    channel observed{diagnostics::services{{}, profile}};
    expect_failure(observed.publish({root, root}), channel_error::duplicate_identity);
    std::ostringstream trace;
    EXPECT_TRUE(profile->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("accessibility.publish") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(trace.str().find("failed") != std::string::npos,
              diagnostics::instrumentation_enabled);
}

/// @brief Reject each out-of-range budget before allocating queue storage.
class invalid_limits_test : public ::testing::TestWithParam<limits>
{
};

/// @brief An unsuccessful factory has no partially initialized channel.
TEST_P(invalid_limits_test, RejectsInvalidBudgets)
{
    const auto created = channel::create(GetParam());
    expect_failure(created, channel_error::invalid_limits);
    EXPECT_EQ(created.value_if(), nullptr);
}

INSTANTIATE_TEST_SUITE_P(Budgets, invalid_limits_test,
                         ::testing::ValuesIn(std::array{
                             limits{.max_nodes = 0}, limits{.max_nodes = 65537},
                             limits{.max_requests = 0}, limits{.max_requests = 65537},
                             limits{.max_text_bytes = 0}, limits{.max_text_bytes = 67'108'865}}));
} // namespace atlas::accessibility::tests
