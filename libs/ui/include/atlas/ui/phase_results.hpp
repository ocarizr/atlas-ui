/**
 * @file
 * @brief Immutable ordered phase output retaining its frame identity and allocation policy.
 */
#pragma once
#include <atlas/jobs/job_result.hpp>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <vector>

namespace atlas::ui
{
class frame_executor; ///< Owner-thread coordinator publishing joined results.

/// @brief The frame remains usable after preflight refusal. An admitted failure latches it.
enum class frame_errc : std::uint8_t
{
    none,                ///< Accepted and complete.
    invalid_request,     ///< Invalid limits, phase name, callback, identity or priority.
    wrong_thread,        ///< Worker, foreign owner or reentrant access.
    invalid_state,       ///< No open successful frame for this operation.
    arithmetic_overflow, ///< A geometry value or extent cannot be represented.
    capacity_exceeded,   ///< Item, output, phase or scheduler admission limit.
    stopped,             ///< Worker pool no longer accepting work.
    storage_exhausted,   ///< Private storage unavailable.
    cancelled,           ///< Cooperative cancellation observed.
    callback_failed      ///< Kernel, notification or declared-access failure.
};

/// @brief Preserve the scheduler's numeric cause when the failure arose during execution.
struct frame_status
{
    frame_errc code{frame_errc::none};        ///< Stable domain category.
    std::optional<jobs::job_failure> cause{}; ///< Absent for frame preflight failures.

    /// @brief Map scheduler refusals while preserving their original cause.
    [[nodiscard]] static frame_status from_job(const jobs::job_failure& failure) noexcept;

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return code == frame_errc::none;
    } ///< Success only after all accepted callbacks joined.
};

/// @brief Explicit publication identity; zero denotes an empty or moved-from result.
struct phase_identity
{
    std::uint64_t frame = 0;   ///< Application-chosen increasing frame identity.
    std::uint32_t ordinal = 0; ///< One-based attempted phase within that frame.
    bool operator==(const phase_identity&) const = default; ///< Compare the complete identity.
};

namespace detail
{
/// @brief Only the executing phase mutates this storage before publication.
template <typename T> struct phase_storage
{
    phase_storage(std::shared_ptr<std::pmr::memory_resource> resource, phase_identity id,
                  std::size_t count)
        : memory(std::move(resource)), identity(id), values(0, memory.get())
    {
        values.resize(count);
    } ///< Construct outputs before job admission; destruction retains the resource.

    std::shared_ptr<std::pmr::memory_resource>
        memory;                 ///< Outlives all values and container metadata.
    phase_identity identity;    ///< Immutable once the result is published.
    std::pmr::vector<T> values; ///< Exclusive slices during execution; const reads after join.
};
} // namespace detail

/// @brief Copies retain immutable values; publication to another thread still needs
/// synchronization.
template <typename T> class phase_results
{
  public:
    phase_results() = default; ///< Empty identity-zero result, never a failed partial publication.

    [[nodiscard]] frame_status status() const noexcept
    {
        return status_;
    } ///< A rejected phase exposes no partial output.

    phase_identity identity() const noexcept
    {
        return data_ ? data_->identity : phase_identity{};
    } ///< Identify this joined phase without inspecting worker completion order.

    std::span<const T> values() const noexcept
    {
        return data_ ? std::span<const T>{data_->values} : std::span<const T>{};
    } ///< Borrow only while at least one result copy remains alive.
  private:
    friend class frame_executor; ///< Only a completed execution can publish mutable storage.

    explicit phase_results(frame_status status) : status_{status}
    {
    } ///< Preserve refusal without retaining work storage.

    explicit phase_results(std::shared_ptr<const detail::phase_storage<T>> data)
        : data_(std::move(data))
    {
    } ///< Retain the prepared allocation and its immutable identity.

    frame_status status_;                                  ///< Preflight or joined outcome.
    std::shared_ptr<const detail::phase_storage<T>> data_; ///< Shared immutable payload ownership.
};
} // namespace atlas::ui
