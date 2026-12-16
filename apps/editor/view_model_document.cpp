/** @file @brief Typed schema transactions with separate saved and authored revisions. */
#include "view_model_document.hpp"
#include <atlas/mvvm_content/document.hpp>
#include <limits>

namespace atlas::editor
{
namespace
{
constexpr std::size_t limit = 32; ///< Maximum retained revisions in either direction.

/// @brief Both history stacks reserve their full capacity before editing starts.
void retain(auto& stack, auto&& value)
{
    if (stack.size() == limit)
    {
        stack.erase(stack.begin());
    }

    stack.push_back(std::forward<decltype(value)>(value));
}
} // namespace

/// @brief Validate the starting source before opening its history.
view_model_document::view_model_document(mvvm::definition source, bool saved)
    : current_{std::move(source), 1}, saved_{saved ? 1U : 0U}
{
    (void)mvvm_content::write_xml(current_.source);
    undo_.reserve(limit);
    redo_.reserve(limit);
}

/// @brief Borrow current declarations for the draft Inspector.
const mvvm::definition& view_model_document::definition() const noexcept
{
    return current_.source;
}

/// @brief Compare the active revision with the persisted revision.
bool view_model_document::dirty() const noexcept
{
    return current_.id != saved_;
}

/// @brief Check for retained prior revisions.
bool view_model_document::can_undo() const noexcept
{
    return !undo_.empty();
}

/// @brief Check for retained undone revisions.
bool view_model_document::can_redo() const noexcept
{
    return !redo_.empty();
}

/// @brief Validate the complete candidate before updating either history stack.
void view_model_document::replace(mvvm::definition source)
{
    if (mvvm_content::write_xml(source) == mvvm_content::write_xml(current_.source))
    {
        return;
    }

    if (next_ == std::numeric_limits<std::uint64_t>::max())
    {
        throw std::overflow_error("ViewModel history identities exhausted");
    }

    retain(undo_, std::move(current_));
    current_ = {std::move(source), next_++};
    redo_.clear();
}

/// @brief Move a complete revision between preallocated history stacks.
bool view_model_document::restore(bool forward)
{
    auto& from = forward ? redo_ : undo_;
    auto& to = forward ? undo_ : redo_;
    if (from.empty())
    {
        return false;
    }

    retain(to, std::move(current_));
    current_ = std::move(from.back());
    from.pop_back();
    return true;
}

/// @brief Restore the most recent prior revision.
bool view_model_document::undo()
{
    return restore(false);
}

/// @brief Reapply the most recent undone revision.
bool view_model_document::redo()
{
    return restore(true);
}

/// @brief Mark the current revision after persistence succeeds.
void view_model_document::mark_saved() noexcept
{
    saved_ = current_.id;
}
} // namespace atlas::editor
