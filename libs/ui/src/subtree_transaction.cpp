/** @file @brief Public bounded composition transaction over existing private UI staging. */
#include "virtual_input_edit.hpp"
#include "virtual_tree_edit.hpp"
#include <atlas/ui/subtree_transaction.hpp>

namespace atlas::ui
{
/// @brief Input admission is checked before the tree is guarded or cloned.
class subtree_transaction::impl
{
  public:
    /// @brief Validate the shared session before constructing either mutable guard.
    impl(element_tree& source, input_session& routes)
    {
        detail::input_edit::require_idle(routes, source.snapshot().session());
        input = std::make_unique<detail::input_edit>(routes);
        edit = std::make_unique<detail::tree_edit>(source);
    }

    void check() const
    {
        if (committed)
        {
            throw std::logic_error("subtree transaction already committed");
        }
    } ///< Reject reuse after publication.

    std::unique_ptr<detail::input_edit> input; ///< Registration candidate and owner guard.
    std::unique_ptr<detail::tree_edit> edit;   ///< Bounded tree draft and owner guard.
    bool committed = false;                    ///< Exactly one publication is permitted.
};

/// @brief Clone only after both owner/session invariants have been checked.
subtree_transaction::subtree_transaction(element_tree& tree, input_session& input)
    : impl_(std::make_unique<impl>(tree, input))
{
}

/// @brief Guards release during both normal completion and exception unwinding.
subtree_transaction::~subtree_transaction() = default;

/// @brief Expose a draft tree only before publication.
element_tree& subtree_transaction::tree()
{
    impl_->check();
    return impl_->edit->draft();
}

/// @brief Reuse ordinary input validators against the unpublished tree and registrations.
input_session& subtree_transaction::input()
{
    impl_->check();
    return impl_->input->configuration(impl_->edit->draft());
}

/// @brief Retained generation translation is checked against the draft membership.
element_handle subtree_transaction::staged(element_handle live) const
{
    impl_->check();
    return impl_->edit->staged(live);
}

/// @brief Speculative handles require an independent binding generation for async tickets.
element_handle subtree_transaction::published(element_handle draft) const
{
    impl_->check();
    return impl_->edit->published(draft);
}

/// @brief Reorder complete child sequences without rebuilding retained entries.
void subtree_transaction::order_children(element_handle parent,
                                         std::span<const element_handle> children)
{
    impl_->check();
    impl_->edit->order_children(parent, children);
}

/// @brief Stage translated handlers before committing structural changes.
void subtree_transaction::bind(element_handle draft, std::shared_ptr<input_handler> handler,
                               interaction_options options)
{
    impl_->check();
    impl_->input->add(impl_->edit->published(draft), std::move(handler), options);
}

/// @brief Retired handlers remain alive through their normal disable/end boundary.
void subtree_transaction::retire(element_handle live)
{
    impl_->check();
    impl_->input->retire(live);
}

/// @brief Avoid applying physical focused-row compensation after logical source rebasing.
void subtree_transaction::manage_scroll_anchor(element_handle draft)
{
    impl_->check();
    impl_->input->manage_anchor(impl_->edit->published(draft));
}

/// @brief All potentially throwing work precedes the nonallocating publication swaps.
void subtree_transaction::commit()
{
    impl_->check();
    impl_->input->validate_configuration();
    impl_->edit->commit();
    impl_->input->commit();
    impl_->committed = true;
}
} // namespace atlas::ui
