/** @file @brief Owner-thread document sessions and independent recovery persistence. */
#pragma once
#include "document_session.hpp"
#include <functional>

namespace atlas::editor
{
/// @brief Explicit persistence operations, completed before returning to the workspace owner.
struct document_storage
{
    /// @brief A missing or rejected source returns empty. Use exists to distinguish them.
    std::function<std::optional<ui_content::document>(const std::filesystem::path&)> read;
    /// @brief Atomically replace only after all authored bytes have been written.
    std::function<bool(const std::filesystem::path&, const ui_content::document&)> write;
    /// @brief Remove an owned checkpoint; absence succeeds.
    std::function<bool(const std::filesystem::path&)> remove;
    /// @brief Optional native path comparison after lexical normalization.
    std::function<bool(const std::filesystem::path&, const std::filesystem::path&)> same_path{};
    /// @brief Optional metadata-only existence query, including malformed checkpoints.
    std::function<std::optional<bool>(const std::filesystem::path&)> exists{};
};

/// @brief Explicit dirty-document retirement policy.
enum class close_policy : std::uint8_t
{
    preserve, ///< Keep dirty authoring in recovery before releasing the session.
    discard   ///< Explicitly remove the checkpoint before releasing the session.
};

/// @brief Value snapshot for document tabs without exposing mutable session ownership.
struct document_tab
{
    std::uint64_t id;           ///< Stable document owner.
    std::filesystem::path path; ///< Persistent source target.
    bool dirty;                 ///< Live history differs from the saved revision.
};

/// @brief Derive a separate document-local recovery filename.
[[nodiscard]] std::filesystem::path recovery_path(const std::filesystem::path& source);

/// @brief Own up to 32 sessions, with no asynchronous callback borrowing their state.
class document_workspace
{
  public:
    /// @brief Retain composition services and require a complete persistence adapter.
    document_workspace(ui_content::construction options, document_storage storage);
    [[nodiscard]] bool valid() const noexcept;             ///< Complete storage services.
    [[nodiscard]] document_session* try_active() noexcept; ///< Null while no document is open.
    /// @brief Return zero on failure. Load a private candidate or activate the existing owner for
    /// the normalized path.
    [[nodiscard]] std::uint64_t open(std::filesystem::path path,
                                     std::shared_ptr<streaming::catalog_streamer> assets = {});
    /// @brief Create a fresh document only if neither an owner nor persistent data uses the path.
    [[nodiscard]] std::uint64_t create(std::filesystem::path path);
    /// @brief Restore a checkpoint even when the saved source is malformed.
    [[nodiscard]] std::uint64_t open_recovery(std::filesystem::path path);
    bool activate(std::uint64_t id);          ///< Select a live stable identity.
    bool cycle();                             ///< Select the next open document in insertion order.
    [[nodiscard]] document_session& active(); ///< Borrow until close or workspace destruction.
    [[nodiscard]] const std::filesystem::path& path() const; ///< Active persistent target.
    [[nodiscard]] std::uint64_t active_id() const noexcept;  ///< Zero when no sessions remain.
    [[nodiscard]] std::size_t size() const noexcept;         ///< Number of live document owners.
    [[nodiscard]] std::vector<document_tab> tabs() const;    ///< Open documents in insertion order.
    [[nodiscard]] std::optional<std::uint64_t>
    open_id(const std::filesystem::path& path) const; ///< Match an open source without reading it.
    /// @brief Borrow a participating dirty draft without changing active document or selection.
    [[nodiscard]] const ui_content::document* draft_for(const std::filesystem::path& path) const;
    [[nodiscard]] bool
    recovery_pending() const; ///< Preexisting checkpoint awaits an explicit choice.
    bool save();     ///< Mark saved only after atomic replacement and recovery removal succeed.
    bool save_all(); ///< Return false before any write if a tab has unresolved recovery.
    bool reopen();   ///< Preserve unsaved edits in recovery before loading the source.
    [[nodiscard]] bool recover(); ///< Explicitly restore validated recovery as dirty authoring.
    bool checkpoint_all(); ///< Persist every changed dirty revision, preserving earlier successes.
    bool close(std::uint64_t id, close_policy policy); ///< Failure retains the selected session.
    /// @brief Rebind each preview to the current immutable source snapshot.
    bool refresh_assets(const std::shared_ptr<streaming::catalog_streamer>& mount,
                        const std::function<bool()>& persist = {});
    bool references_asset(assets::asset_ref reference) const; ///< Check every live history.
    /// @brief Validate every preview before saving selection and publishing any replacement.
    bool select_palette(std::shared_ptr<const ui::palette> candidate,
                        const std::function<bool()>& persist = {});

  private:
    /// @brief One stable owner of authoring, preview and persistence state.
    struct entry
    {
        std::uint64_t id;                       ///< Never reused in this workspace.
        std::filesystem::path path;             ///< Normalized host-selected source filename.
        std::unique_ptr<document_session> view; ///< History and preview owned by this entry.
        std::uint64_t checkpoint = 0;           ///< Last revision successfully checkpointed.
        std::uint64_t opened = 0;               ///< Initial revision before local edits.
        bool recovery_pending = false;          ///< Protect an earlier owner's unsaved bytes.
    };

    entry& selected();             ///< Borrow from a nonempty workspace.
    const entry& selected() const; ///< Borrow from a nonempty workspace without mutation.
    /// @brief Build before publishing a newly allocated identity.
    std::uint64_t insert(std::filesystem::path path, ui_content::document source, bool saved,
                         std::shared_ptr<streaming::catalog_streamer> assets = {});
    bool save(entry& item);       ///< Persist one owned document independently of selection.
    bool checkpoint(entry& item); ///< Successful persistence alone advances checkpoint state.
    /// @brief Respect backend-specific path identity.
    bool owns(const entry& item, const std::filesystem::path& path) const;
    std::optional<bool>
    exists(const std::filesystem::path& path) const; ///< Probe source or recovery presence.
    ui_content::construction options_;               ///< Services outlive all document owners.
    document_storage storage_;                       ///< Synchronous persistence boundary.
    std::vector<entry> entries_;                     ///< Bounded, insertion-ordered ownership.
    std::uint64_t next_id_ = 1;                      ///< Monotonic document identity.
    std::uint64_t active_ = 0; ///< Selected identity independent of vector locations.
};
} // namespace atlas::editor
