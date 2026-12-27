/** @file @brief Private immutable tables and bounded owner notification storage. */
#pragma once
#include <atlas/localization/context.hpp>
#include <atomic>

#include <thread>

namespace atlas::localization::detail
{
/// @brief Compact key order is independent of XML declaration order.
struct catalog
{
    definition data;                                  ///< Validated canonical tags and messages.
    std::vector<std::string> keys;                    ///< Sorted fallback schema.
    std::vector<std::vector<const message*>> entries; ///< Language/key index; null means fallback.
};

/// @brief Construct all indices before a publication can replace the active catalog.
using prepared = catalog_result<std::shared_ptr<const catalog>>; ///< Immutable catalog outcome.
prepared prepare(definition source) noexcept; ///< Validate and index before publication.
validation_result canonicalize(
    definition& source,
    std::vector<validation_slot>& slots) noexcept; ///< Normalize a validated private candidate.

/// @brief Shared cancellation survives token destruction and queued notification capture.
struct observer
{
    std::atomic<bool> active{true};              ///< Token reset may cancel from another thread.
    std::function<bool(std::uint64_t)> callback; ///< Called only on the owner.
};

/// @brief One mutable context, with no UI, storage or native SDK dependency.
struct translation
{
    const language* table; ///< Immutable provenance.
    const message* entry;  ///< Pre-resolved fallback message.
};

/// @brief One mutable context with pre-resolved key slots.
struct context_state
{
    std::thread::id owner = std::this_thread::get_id(); ///< Creator affinity.
    std::uint64_t identity = 0;                         ///< Unique key ownership domain.
    std::uint64_t revision = 1;                         ///< Checked monotonic publication counter.
    std::shared_ptr<const catalog> tables;              ///< Immutable current catalog.
    publication_statistics allocations;                 ///< Cumulative publication buffer census.
    std::unique_ptr<translation[]> resolved;        ///< O(1) translation lookup after publication.
    std::string selected;                           ///< Requested canonical tag.
    plural_selector selector;                       ///< Native or injected cardinal selector.
    diagnostics::services sinks;                    ///< Optional diagnostics.
    std::vector<std::weak_ptr<observer>> observers; ///< At most 1,024 live registrations.
    bool notifying = false;                         ///< Reject recursive mutation without blocking.
    validation_result
    check(bool mutation = false) const noexcept; ///< Validate owner and notification phase.
    /// @brief Prepare a complete observer batch and fallback map before publication.
    validation_result publish(std::shared_ptr<const catalog> candidate, std::string tag) noexcept;
    ///< Prepare observer batch before changing any committed state.
};

} // namespace atlas::localization::detail
