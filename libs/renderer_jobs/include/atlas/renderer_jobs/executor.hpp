/**
 * @file
 * @brief Capture-free recording adapter over an existing application job dispatcher.
 */
#pragma once
#include <atlas/jobs/job_dispatcher.hpp>
#include <atlas/renderer/recording.hpp>

namespace atlas::renderer_jobs
{
/// @brief Borrow an existing pool; never create workers or submit graphics queues here.
class executor final : public renderer::recording_executor
{
  public:
    explicit executor(jobs::job_dispatcher dispatcher,
                      jobs::range_policy policy = {1}); ///< Borrow workers and
                                                        ///< retain explicit policy.
    /// @brief A malformed range policy never admits a callback, even for an empty span.
    [[nodiscard]] bool valid() const noexcept;
    /// @brief Join every accepted child even on recording failure or cancellation.
    renderer::recording_result
    execute(std::span<renderer::recording_task* const> tasks) noexcept override;

  private:
    jobs::job_dispatcher dispatcher_; ///< Application owns and outlives the worker pool.
    jobs::range_policy policy_; ///< Positive maximum recording tasks per callback and assignment.
};
} // namespace atlas::renderer_jobs
