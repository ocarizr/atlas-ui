/**
 * @file
 * @brief Joined executor contract for exclusive recording without owning worker threads.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <atomic>
#include <cstdint>
#include <functional>
#include <span>

namespace atlas::renderer
{
/// @brief Coarse scheduling policy selected from measured CPU recording cost.
struct recording_options
{
    std::uint32_t min_draws_per_batch = 4096; ///< Minimum average draws before adding a batch.
    std::uint32_t max_batches = 4;            ///< Also limited by the renderer's capacity.
    bool allow_software_parallel =
        false; ///< Opt in after measuring software rasterizer CPU contention.

    /// @brief Validate positive grain and bounded command concurrency before admission.
    [[nodiscard]] bool valid() const noexcept
    {
        return min_draws_per_batch != 0 && max_batches > 0 && max_batches <= 64;
    }
};

/// @brief Observational result for the last successfully submitted frame.
struct recording_statistics
{
    std::uint32_t command_lists = 0;  ///< Lists submitted in stable frame order.
    std::uint32_t worker_batches = 0; ///< Batches handed to the borrowed executor.
    std::uint64_t draws = 0;          ///< Total validated draw packets.
};

/// @brief Actual completed GPU intervals, separate from CPU recording and submission duration.
struct gpu_timing_statistics
{
    std::uint64_t completed_frames = 0; ///< Fence-completed measured pass submissions.
    double last_duration_us = 0; ///< Latest completed GPU timestamp interval in microseconds.
    std::uint64_t completed_passes = 0;  ///< Calibrated per-pass intervals exported successfully.
    std::uint64_t dropped_intervals = 0; ///< Query, calibration, cancellation or capture losses.
    std::uint64_t calibration_failures = 0; ///< Frames whose CPU alignment was rejected.
    std::uint64_t cancelled_frames = 0;     ///< Instrumented frames abandoned before publication.
};

/// @brief CPU recording outcomes independent of submission and GPU completion.
enum class recording_errc : std::uint8_t
{
    incomplete,        ///< No terminal publication yet.
    already_started,   ///< Only the first caller may record.
    failed,            ///< The exclusive recording operation failed.
    invalid_task,      ///< Missing recording callback.
    invalid_policy,    ///< A grain, assignment or batch limit was invalid.
    wrong_thread,      ///< A join was attempted outside the coordinator.
    cancelled,         ///< The injected scheduler cancelled the operation.
    capacity_exceeded, ///< The scheduler or renderer could not reserve the requested work.
    stopped,           ///< Scheduler admission has ended.
    recording,         ///< A callback attempted to reenter submission.
    rejected_frame,    ///< Frame validation failed.
    backend_failed     ///< Initialization or command submission failed.
};
using recording_result = result<void, recording_errc>; ///< One CPU task outcome.

/// @brief One exclusive operation, borrowed until the executor joins all accepted work.
class recording_task
{
  public:
    virtual ~recording_task() = default; ///< Release only after every accepted task has joined.
    recording_result try_run() noexcept; ///< Publish one terminal outcome.
    recording_result outcome() const noexcept; ///< Observe without waiting or retrying.
  protected:
    virtual bool record() = 0; ///< Record into this task's exclusive native context.
  private:
    /// @brief The terminal states publish all writes from record().
    enum class phase : std::uint8_t
    {
        pending,   ///< Unclaimed.
        running,   ///< Exclusively owned.
        succeeded, ///< Commands ready.
        failed     ///< Failure published.
    };
    std::atomic<phase> state_{
        phase::pending}; ///< Pending, recording, succeeded or failed publication.
};

/// @brief Synchronous join boundary over an application's existing worker scheduler.
class recording_executor
{
  public:
    virtual ~recording_executor() = default; ///< Owns no renderer or device.
    /// @brief Join all accepted work before returning, including on cancellation and failure.
    virtual recording_result execute(std::span<recording_task* const> tasks) = 0;
};
} // namespace atlas::renderer
