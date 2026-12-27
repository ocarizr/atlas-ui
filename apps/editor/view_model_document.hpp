/** @file @brief Independent revision history for one typed ViewModel source. */
#pragma once
#include <atlas/mvvm/schema.hpp>
#include <optional>

namespace atlas::editor
{
/// @brief Validate schema edits before publishing them into a bounded undo history.
class view_model_document
{
  public:
    /// @brief Open a validated schema and reserve its independent history.
    static std::optional<view_model_document> open(mvvm::definition source, bool saved = false);

    /// @brief Read the active schema draft.
    [[nodiscard]] const mvvm::definition& definition() const noexcept;
    /// @brief Check whether the active revision needs saving.
    [[nodiscard]] bool dirty() const noexcept;
    /// @brief Check whether a prior revision can be restored.
    [[nodiscard]] bool can_undo() const noexcept;
    /// @brief Check whether an undone revision can be reapplied.
    [[nodiscard]] bool can_redo() const noexcept;
    /// @brief Validate and retain one authored edit.
    [[nodiscard]] bool replace(mvvm::definition source);
    /// @brief Restore the prior authored revision.
    bool undo();
    /// @brief Reapply an undone revision.
    bool redo();
    /// @brief Record the revision that persistence accepted.
    void mark_saved() noexcept;

  private:
    /// @brief Only open validated definitions.
    explicit view_model_document(mvvm::definition source, bool saved);

    /// @brief Pair a complete source with its persistence identity.
    struct revision
    {
        mvvm::definition source; ///< Authored declarations including defaults.
        std::uint64_t id;        ///< Monotonically assigned history identity.
    };

    /// @brief Restore a revision without changing its saved identity.
    bool restore(bool forward);
    /// @brief Active validated schema.
    revision current_;
    /// @brief Bounded revision stacks in edit order.
    std::vector<revision> undo_, redo_;
    /// @brief Next revision identity for a successful edit.
    std::uint64_t next_ = 2;
    /// @brief Revision accepted by persistence.
    std::uint64_t saved_ = 0;
};
} // namespace atlas::editor
