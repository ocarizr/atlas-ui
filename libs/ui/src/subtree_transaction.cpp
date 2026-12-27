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
        const auto session = source.snapshot().session();
        if (!session)
        {
            status = {frame_errc::storage_exhausted};
            return;
        }

        status = detail::input_edit::require_idle(routes, session);
        if (!status)
        {
            return;
        }

        input = std::make_unique<detail::input_edit>(routes);
        status = input->status();
        if (!status)
        {
            return;
        }

        edit = std::make_unique<detail::tree_edit>(source);
        status = edit->status();
    }

    frame_status check() const noexcept
    {
        return committed ? frame_status{frame_errc::invalid_state} : status;
    } ///< A failed stage cannot later publish.

    frame_status status{};                    ///< First staging rejection.
    element_tree unavailable{tree_limits{0}}; ///< Inert access after commit or failed construction.
    input_session unavailable_input{unavailable,
                                    input_limits{.max_nodes = 0}}; ///< No live owner alias.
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

/// @brief Rejected or already committed edits cannot be reused.
bool subtree_transaction::valid() const noexcept
{
    return static_cast<bool>(impl_->check());
}

/// @brief Expose a draft tree only before publication.
element_tree& subtree_transaction::tree()
{
    return valid() ? impl_->edit->draft() : impl_->unavailable;
}

/// @brief Reuse ordinary input validators against the unpublished tree and registrations.
input_session& subtree_transaction::input()
{
    if (!valid())
    {
        return impl_->unavailable_input;
    }

    auto& candidate = impl_->input->configuration(impl_->edit->draft());
    impl_->status = candidate.initialization();
    return candidate;
}

/// @brief Retained generation translation is checked against the draft membership.
element_handle subtree_transaction::staged(element_handle live) const
{
    if (!valid())
    {
        return {};
    }

    return impl_->edit->staged(live);
}

/// @brief Speculative handles require an independent binding generation for async tickets.
element_handle subtree_transaction::published(element_handle draft) const
{
    if (!valid())
    {
        return {};
    }

    return impl_->edit->published(draft);
}

/// @brief Reorder complete child sequences without rebuilding retained entries.
frame_status subtree_transaction::order_children(element_handle parent,
                                                 std::span<const element_handle> children)
{
    if (!valid())
    {
        return impl_->check();
    }

    impl_->status = impl_->edit->order_children(parent, children);
    return impl_->status;
}

/// @brief Stage translated handlers before committing structural changes.
frame_status subtree_transaction::bind(element_handle draft, std::shared_ptr<input_handler> handler,
                                       interaction_options options)
{
    if (!valid())
    {
        return impl_->check();
    }

    impl_->status = impl_->input->add(impl_->edit->published(draft), std::move(handler), options);
    return impl_->status;
}

/// @brief Retired handlers remain alive through their normal disable/end boundary.
frame_status subtree_transaction::retire(element_handle live)
{
    if (!valid())
    {
        return impl_->check();
    }

    impl_->input->retire(live);
    return {};
}

/// @brief Avoid applying physical focused-row compensation after logical source rebasing.
frame_status subtree_transaction::manage_scroll_anchor(element_handle draft)
{
    if (!valid())
    {
        return impl_->check();
    }

    impl_->status = impl_->input->manage_anchor(impl_->edit->published(draft));
    return impl_->status;
}

/// @brief All potentially throwing work precedes the nonallocating publication swaps.
frame_status subtree_transaction::commit()
{
    if (!valid())
    {
        return impl_->check();
    }

    impl_->status = impl_->input->validate_configuration();
    if (!valid())
    {
        return impl_->status;
    }

    impl_->status = impl_->edit->commit();
    if (!valid())
    {
        return impl_->status;
    }

    impl_->input->commit();
    impl_->committed = true;
    return {};
}
} // namespace atlas::ui
