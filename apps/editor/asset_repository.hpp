/** @file @brief Editor-owned catalog transactions over a separate persistence boundary. */
#pragma once
#include <atlas/application/project_descriptor.hpp>
#include <atlas/streaming/catalog_streamer.hpp>
#include <functional>

namespace atlas::editor
{
/// @brief Typed inspection failures that prevent an acquired source from being published.
enum class inspection_issue : std::uint8_t
{
    none,                  ///< Inspection accepted the source.
    acquisition_failed,    ///< The source was unavailable before inspection.
    budget_exhausted,      ///< No admissible input buffer.
    write_failed,          ///< Destination could not be staged or published.
    source_changed,        ///< Snapshot changed before owner publication.
    invalid_content,       ///< Source failed its format contract.
    presentation_mismatch, ///< Authored UI role differs from the catalog role.
    invalid_shader,        ///< Shader does not match either material binding layout.
    invalid_view_model,    ///< Authored schema failed semantic or XML validation.
    invalid_localization   ///< Authored localization contents failed validation.
};

/// @brief Per-transfer limits for raw ranges and retained document input.
struct import_limits
{
    std::size_t chunk_bytes = std::size_t{1024} * 1024;       ///< Maximum raw range.
    std::size_t buffer_bytes = std::size_t{16} * 1024 * 1024; ///< Total admitted input.
};

/// @brief Import-only counters, independent of OS cache and parser allocations.
struct import_progress
{
    std::uint64_t completed{}; ///< Exact bytes processed.
    std::uint64_t total{};     ///< Snapshot extent.
    std::size_t peak_bytes{};  ///< Peak streamer admission.
    std::uint64_t buffers{};   ///< Successful input buffer allocations.
    double seconds{};          ///< Wall time through acquisition.
};

/// @brief Private copy retained through the durable catalog commit.
class staged_source
{
  public:
    virtual ~staged_source() = default;                            ///< Discard unless committed.
    virtual bool publish(const std::filesystem::path& target) = 0; ///< Exclusive rename.
    virtual void commit() noexcept = 0; ///< Keep the file after catalog publication.
};

/// @brief Worker-prepared input for a private owner transaction.
struct asset_payload
{
    std::shared_ptr<const streaming::asset_bytes> bytes; ///< Bounded acquired bytes.
    std::vector<assets::asset_ref> dependencies;         ///< Validated typed references.
    std::string digest;                                  ///< SHA-256 of acquired source bytes.
    std::uint64_t streamed_size{};           ///< Extent when raw bytes are no longer resident.
    std::shared_ptr<staged_source> staged{}; ///< Optional private destination.
    inspection_issue issue = inspection_issue::none; ///< Owner must reject before publication.
};

/// @brief An acquisition owns all callback state and drains before destruction.
class asset_read
{
  public:
    virtual ~asset_read() = default;    ///< Retire accepted work on its owner.
    virtual bool ready() const = 0;     ///< Poll without waiting.
    virtual asset_payload take() = 0;   ///< Consume only after readiness.
    virtual void cancel() noexcept = 0; ///< Request cooperative cancellation.

    /// @brief Snapshot of admitted work.
    virtual import_progress progress() const
    {
        return {};
    }

    /// @brief Recheck a mutable source after owner-side validation.
    virtual bool verify_source() const
    {
        return true;
    }
};

/// @brief Import parameters passed to the storage adapter before admission.
struct asset_transfer;

/// @brief Infrastructure has exclusive file access; catalog mutations remain owner-only.
class asset_store
{
  public:
    virtual ~asset_store() = default; ///< Store outlives accepted reads.
    virtual std::unique_ptr<asset_read>
    read(const asset_transfer& request) = 0; ///< Stream ready jobs.
    /// @brief Reject unauthorized roots, traversal and links that escape the workspace.
    virtual std::filesystem::path locate(const assets::source_locator& source) const = 0;

    /// @brief Expose the descriptor when this store owns an external project.
    virtual const application::project_descriptor* project_layout() const noexcept
    {
        return nullptr;
    }

    virtual bool exists(const assets::source_locator& source) const = 0; ///< Probe metadata.
    virtual bool
    create(const assets::source_locator& target,
           std::span<const std::uint8_t> bytes) = 0; ///< Atomic create without replace.
    virtual bool
    rollback(const assets::source_locator& target) = 0;        ///< Remove an owned new source.
    virtual bool publish(const assets::catalog& snapshot) = 0; ///< Atomically replace catalog XML.
};

/// @brief Import, register, relink and move use the same revision-checked acquisition.
struct asset_transfer
{
    std::filesystem::path source;  ///< Explicitly selected source, or an authorized locator.
    assets::source_locator target; ///< Destination root must match the asset type.
    assets::asset_type type;       ///< Expected content interpretation.
    std::optional<assets::asset_ref> asset{}; ///< Existing identity for relink/move/refresh.
    bool copy = true;                         ///< False registers bytes already at the target.
    /// @brief Optional validation of changed bytes before admitting a revision.
    std::function<bool(std::span<const std::uint8_t>)> validate_candidate{};
    import_limits limits{}; ///< Storage admission policy.
};

/// @brief Per-record rows remain bounded by the catalog size.
struct asset_row
{
    assets::asset_record record; ///< Stable identity and importer metadata.
    bool missing = false;        ///< Source currently unavailable.
};

/// @brief Immutable snapshots are published only after persistence succeeds.
class asset_repository
{
  public:
    /// @brief Stage a dependent owner edit, then invoke the durable catalog commit once.
    using authored_publication = std::function<bool(assets::asset_ref, const assets::catalog&,
                                                    const std::function<bool()>&)>;
    asset_repository(assets::catalog initial, std::shared_ptr<asset_store> storage,
                     diagnostics::services sinks = {}); ///< Retain one writable origin.

    [[nodiscard]] bool valid() const noexcept
    {
        return storage_ && current_.document().records.size() <= 1024;
    } ///< Complete bounded origin.

    ~asset_repository(); ///< Cancel and drain acquisition before releasing the store.
    asset_repository(const asset_repository&) = delete;             ///< One authoring owner.
    asset_repository& operator=(const asset_repository&) = delete;  ///< Preserve owner identity.
    [[nodiscard]] const assets::catalog& snapshot() const noexcept; ///< Current saved metadata.

    /// @brief Return the project layout provided by the storage adapter.
    [[nodiscard]] const application::project_descriptor* project_layout() const noexcept
    {
        return valid() ? storage_->project_layout() : nullptr;
    }

    /// @brief Resolve a locator through the repository's authorized storage.
    [[nodiscard]] std::filesystem::path locate(const assets::source_locator& source) const
    {
        return valid() ? storage_->locate(source) : std::filesystem::path{};
    }

    [[nodiscard]] std::vector<asset_row>
    browse(assets::asset_type type, std::string_view query = {}) const; ///< Filter paths.
    /// @brief Return direct required and derived references.
    [[nodiscard]] std::vector<assets::asset_ref> dependents(assets::asset_ref asset) const;
    bool begin(asset_transfer request); ///< Admit at most one bounded preparation.
    /// @brief Persist validated authored bytes at a fresh locator; preserve prior sources for undo.
    [[nodiscard]] std::optional<assets::asset_ref>
    write_authored(const assets::source_locator& target, assets::asset_type type,
                   asset_payload payload, std::optional<assets::asset_ref> asset = {},
                   const authored_publication& publish = {});
    bool poll(inspection_issue* issue = nullptr); ///< Publish a current successful result, or
                                                  ///< propagate failure without mutation.
    /// @brief Current or most recently collected import.
    [[nodiscard]] import_progress progress() const;
    void cancel(); ///< Invalidate the pending generation before requesting cancellation.
    [[nodiscard]] bool busy() const noexcept; ///< Ready acquisition still needs owner polling.
    bool remove(assets::asset_ref asset);     ///< Reject referenced assets before persistence.
    /// @brief Advance importer settings and invalidate derived products and dependent revisions.
    bool configure(assets::asset_ref asset, std::uint32_t settings_version);
    /// @brief Persist a previous snapshot, rejecting removal of externally referenced identities.
    bool undo(const std::function<bool(assets::asset_ref)>& referenced = {});
    /// @brief Restore the next snapshot with the same reference protection.
    bool redo(const std::function<bool(assets::asset_ref)>& referenced = {});

  private:
    /// @brief Retain one independently owned acquisition until owner collection.
    struct pending
    {
        asset_transfer request;           ///< Private source and destination.
        std::unique_ptr<asset_read> read; ///< All worker output is owned here.
        std::uint64_t generation;         ///< Admission catalog generation.
    };

    bool
    commit(assets::catalog_document draft); ///< Validate and persist before publishing history.
    /// @brief Advance transitive dependents and discard stale derived bindings.
    bool invalidate(assets::catalog_document& draft, assets::asset_ref changed);
    /// @brief Persist history restoration before moving either stack.
    bool restore(bool forward, const std::function<bool(assets::asset_ref)>& referenced);
    /// @brief Require a live identity of the expected type.
    assets::asset_record* record(assets::catalog_document& draft, assets::asset_ref ref);
    /// @brief Commit an already validated candidate while retaining rollback ownership.
    bool persist_import(const asset_transfer& request, const asset_payload& payload,
                        assets::catalog_document draft, inspection_issue* issue);
    /// @brief Validate and publish a complete acquisition after the generation check.
    bool publish_candidate(pending& accepted, asset_payload payload, inspection_issue* issue);
    assets::catalog current_;                  ///< Published read-only metadata.
    std::shared_ptr<asset_store> storage_;     ///< Infrastructure retained through pending reads.
    diagnostics::services sinks_;              ///< Optional logging and CPU profiling.
    import_progress last_import_{};            ///< Final counters after collection.
    std::optional<pending> pending_;           ///< Bounded single in-flight preparation.
    std::vector<assets::catalog> undo_, redo_; ///< At most 16 immutable snapshots per direction.
    std::uint64_t watermark_;                  ///< Never reuse an ID exposed before undo.
    std::uint64_t generation_ = 1;             ///< Changed on mutation or cancellation.
};
} // namespace atlas::editor
