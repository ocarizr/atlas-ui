/** @file @brief Scoped recording ranges with explicit payloads and terminal joins. */
#include <array>
#include <atlas/jobs/execution.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <new>

namespace atlas::renderer_jobs
{
namespace
{
/// @brief Immutable pointer cells give declared-access tracking a single-level object range.
struct recording_work
{
    renderer::recording_task* task; ///< Borrowed through the joined range's lifetime.
};

/// @brief Keep job types out of the renderer core and preserve distinct rejection causes.
renderer::recording_result translate(const jobs::job_result& result) noexcept
{
    using error = renderer::recording_errc;     ///< Renderer-visible rejection reason.
    using outcome = renderer::recording_result; ///< Joined range status.
    const auto* failure = result.error_if();
    if (!failure)
    {
        return outcome::success();
    }

    switch (failure->code)
    {
        case jobs::job_errc::cancelled:
            return outcome::failure(error::cancelled);
        case jobs::job_errc::stopped:
            return outcome::failure(error::stopped);
        case jobs::job_errc::capacity_exceeded:
        case jobs::job_errc::identity_exhausted:
            return outcome::failure(error::capacity_exceeded);
        case jobs::job_errc::invalid_range:
            return outcome::failure(error::invalid_policy);
        case jobs::job_errc::wrong_thread:
            return outcome::failure(error::wrong_thread);
        case jobs::job_errc::callback_failed:
            if (failure->detail == static_cast<std::uint32_t>(error::already_started))
            {
                return outcome::failure(error::already_started);
            }
            return outcome::failure(error::failed);
        default:
            return outcome::failure(error::failed);
    }
}

/// @brief Check both sides of each body so cancellation after recording still blocks submission.
jobs::job_result record_batch(jobs::job_context& context,
                              std::span<const recording_work> batch) noexcept
{
    for (const auto& item : batch)
    {
        if (context.stop_requested())
        {
            return jobs::job_result::failure(jobs::job_failure{jobs::job_errc::cancelled});
        }

        const auto result = item.task->try_run();
        if (const auto* failure = result.error_if())
        {
            return jobs::job_result::failure(jobs::job_failure{
                jobs::job_errc::callback_failed, static_cast<std::uint32_t>(*failure)});
        }
    }

    if (context.stop_requested())
    {
        return jobs::job_result::failure(jobs::job_failure{jobs::job_errc::cancelled});
    }

    return jobs::job_result::success();
}
} // namespace

/// @brief Preserve caller-selected priority/cancellation without owning scheduler lifetime.
executor::executor(jobs::job_dispatcher dispatcher, jobs::range_policy policy)
    : dispatcher_(std::move(dispatcher)), policy_(policy)
{
}

/// @brief Check the dispatcher-independent policy before validating the borrowed array.
bool executor::valid() const noexcept
{
    return policy_.grain != 0 && (policy_.execution == jobs::range_execution::chunks ||
                                  policy_.execution == jobs::range_execution::single_task);
}

/// @brief Only the calling coordinator observes completion. Worker bodies never wait.
renderer::recording_result
executor::execute(std::span<renderer::recording_task* const> tasks) noexcept
{
    using error = renderer::recording_errc;     ///< Renderer-visible rejection reason.
    using outcome = renderer::recording_result; ///< Joined range status.
    if (!valid())
    {
        return outcome::failure(error::invalid_policy);
    }

    if (tasks.empty())
    {
        return outcome::success();
    }

    if (!jobs::is_coordinator_thread())
    {
        return outcome::failure(error::wrong_thread);
    }

    for (const auto* task : tasks)
    {
        if (!task)
        {
            return outcome::failure(error::invalid_task);
        }
    }

    // The native policy never submits more than 64 batches. Other clients can pass larger spans.
    std::array<recording_work, 64> local{};
    std::unique_ptr<recording_work[]> overflow;
    if (tasks.size() > local.size())
    {
        overflow.reset(new (std::nothrow) recording_work[tasks.size()]);
        if (!overflow)
        {
            return outcome::failure(error::capacity_exceeded);
        }
    }

    std::span<recording_work> work{overflow ? overflow.get() : local.data(), tasks.size()};
    for (std::size_t i = 0; i < tasks.size(); ++i)
    {
        work[i].task = tasks[i];
    }

    const auto completion = dispatcher_.try_parallel_for(
        jobs::job_label{"renderer recording", "renderer.cpu_record"},
        std::span<const recording_work>{work.data(), tasks.size()}, policy_, &record_batch);
    const auto admission = completion.admission();
    if (!admission.has_value())
    {
        return translate(admission);
    }

    return translate(completion.wait_result());
}
} // namespace atlas::renderer_jobs
