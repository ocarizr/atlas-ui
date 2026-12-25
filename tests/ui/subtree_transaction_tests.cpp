/** @file @brief Public subtree staging preserves live identity and rolls back failed edits. */
#include "input_test_support.hpp"
#include <atlas/ui/subtree_transaction.hpp>
#include <gtest/gtest.h>

namespace atlas::ui::tests
{
/// @brief Uncommitted changes never affect the original hierarchy or registration state.
TEST(subtree_transaction, RollsBackAndOrdersRetainedChildren)
{
    element_tree tree;
    const auto host = tree.create();
    const auto first = tree.create(host);
    const auto second = tree.create(host);
    input_session input{tree};
    {
        subtree_transaction edit{tree, input};
        edit.tree().remove(edit.staged(first));
    }
    EXPECT_TRUE(tree.contains(first));
    EXPECT_EQ(tree.first_child(host), first);
    {
        subtree_transaction edit{tree, input};
        const std::array order{edit.staged(second), edit.staged(first)};
        edit.order_children(edit.staged(host), order);
        edit.commit();
    }
    EXPECT_EQ(tree.first_child(host), second);
    EXPECT_EQ(tree.next_sibling(second), first);
}

/// @brief A failed input admission leaves the tree and input owner reusable.
TEST(subtree_transaction, RejectsForeignInputBeforeMutation)
{
    element_tree tree;
    element_tree other;
    input_session input{other};
    subtree_transaction rejected{tree, input};
    EXPECT_FALSE(rejected.valid());
    EXPECT_EQ(rejected.commit().code, frame_errc::invalid_request);
    EXPECT_EQ(tree.size(), 0);
    EXPECT_NE(tree.create(), element_handle{});
}

/// @brief Scoped focus destinations publish with their newly generated elements and bindings.
TEST_F(input_fixture, subtree_transaction_publishes_scoped_navigation)
{
    const auto host = tree.create();
    tree.set_panel(host, horizontal_layout{});
    element_handle first;
    element_handle second;
    {
        subtree_transaction edit{tree, input};
        const auto parent = edit.staged(host);
        const auto a = edit.tree().create(parent);
        const auto b = edit.tree().create(parent);
        layout_style style;
        style.intrinsic = {20, 20};
        edit.tree().set_layout(a, style);
        edit.tree().set_layout(b, style);
        edit.bind(a, handler, {true, true, true});
        edit.bind(b, handler, {true, true, true});
        focus_navigation_options navigation;
        navigation.destinations[static_cast<std::size_t>(focus_direction::right)] = b;
        edit.input().configure_navigation(a, navigation);
        edit.input().configure_accessibility(a, {.name = "First"});
        first = edit.published(a);
        second = edit.published(b);
        edit.commit();
    }
    begin();
    input.focus(first);
    EXPECT_TRUE(input.navigate(focus_direction::right));
    EXPECT_EQ(input.focused(), second);
    input.process({});
    finish();
}

/// @brief An incomplete order must never publish a draft or leave either live owner busy.
TEST(subtree_transaction, RejectsPublicationAfterAnIncompleteOrder)
{
    element_tree tree;
    const auto parent = tree.create();
    const auto child = tree.create(parent);
    input_session input{tree};
    {
        subtree_transaction edit{tree, input};
        ASSERT_TRUE(edit.valid());
        EXPECT_EQ(edit.order_children(edit.staged(parent), {}).code, frame_errc::invalid_request);
        EXPECT_FALSE(edit.commit());
    }
    EXPECT_EQ(tree.first_child(parent), child);
    subtree_transaction retry{tree, input};
    ASSERT_TRUE(retry.valid());
    EXPECT_TRUE(retry.commit());
    EXPECT_FALSE(retry.valid());
    EXPECT_EQ(retry.commit().code, frame_errc::invalid_state);
}
} // namespace atlas::ui::tests
