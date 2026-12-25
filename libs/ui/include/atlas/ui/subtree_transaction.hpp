/**
 * @file
 * @brief Owner-only atomic staging shared by content generators and bounded subtrees.
 */
#pragma once
#include <atlas/ui/input_session.hpp>

namespace atlas::ui
{
/// @brief Stage a bounded tree and input table between frames; borrows both owners until
/// destruction.
class subtree_transaction
{
  public:
    /// @brief Require matching idle owners before cloning their bounded publication state.
    subtree_transaction(element_tree& tree, input_session& input);
    ~subtree_transaction(); ///< Discard unpublished state and release both owner guards.
    subtree_transaction(const subtree_transaction&) = delete; ///< One publication authority.
    subtree_transaction& operator=(const subtree_transaction&) = delete; ///< Never alias staging.
    [[nodiscard]] bool valid()
        const noexcept;   ///< A candidate is usable only before commit and without a prior refusal.
    element_tree& tree(); ///< Borrow the private draft until commit; never retain its reference.
    input_session&
    input(); ///< Configure navigation, semantics and drag against draft handles only.
    element_handle staged(element_handle live) const;     ///< Translate a retained live handle.
    element_handle published(element_handle draft) const; ///< Translate a future live handle.
    frame_status
    order_children(element_handle parent,
                   std::span<const element_handle> children); ///< Complete draft permutation.
    frame_status bind(element_handle draft, std::shared_ptr<input_handler> handler,
                      interaction_options options = {}); ///< Stage a handler for a draft element.
    frame_status retire(element_handle live); ///< Defer old-generation lifecycle cleanup normally.
    frame_status
    manage_scroll_anchor(element_handle draft); ///< Logical source owns scroll compensation.
    frame_status commit(); ///< Publish both candidates without allocation or user callbacks.
  private:
    class impl;                  ///< Keeps registry and input implementation details private to ui.
    std::unique_ptr<impl> impl_; ///< Must not outlive the borrowed tree and input owners.
};
} // namespace atlas::ui
