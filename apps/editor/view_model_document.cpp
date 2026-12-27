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
std::optional<view_model_document> view_model_document::open(mvvm::definition source, bool saved)
{
    if (!mvvm_content::try_write_xml(source).has_value())
    {
        return std::nullopt;
    }

    return view_model_document{std::move(source), saved};
}

/// @brief Initialize a validated document with bounded edit history.
view_model_document::view_model_document(mvvm::definition source, bool saved)
    : current_{std::move(source), 1}, saved_{saved ? 1U : 0U}
{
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
bool view_model_document::replace(mvvm::definition source)
{
    const auto candidate = mvvm_content::try_write_xml(source);
    const auto prior = mvvm_content::try_write_xml(current_.source);
    if (!candidate.has_value() || !prior.has_value())
    {
        return false;
    }

    if (*candidate.value_if() == *prior.value_if())
    {
        return true;
    }

    if (next_ == std::numeric_limits<std::uint64_t>::max())
    {
        return false;
    }

    retain(undo_, std::move(current_));
    current_ = {std::move(source), next_++};
    redo_.clear();
    return true;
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
