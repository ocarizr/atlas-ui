/** @file @brief Public subtree staging preserves live identity and rolls back failed edits. */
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
    EXPECT_THROW((subtree_transaction{tree, input}), std::invalid_argument);
    EXPECT_EQ(tree.size(), 0);
    EXPECT_NO_THROW(tree.create());
}
} // namespace atlas::ui::tests
