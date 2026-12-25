/** @file @brief Bounded attached ranges with joined cleanup before publication or failure. */
#include "frame_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atomic>

namespace atlas::ui
{
namespace
{
/// @brief Borrowed exclusively until the root's attached lifetime has completely joined.
struct phase_work
{
    detail::phase_task* task; ///< Typed storage/kernel on the executing coordinator's stack.
    std::size_t count;        ///< Validated total element count.
    std::size_t grain;        ///< Coarse chunk length chosen within the admission cap.
    jobs::range_execution assignment; ///< Preserve each planned callback range on either path.
    std::stop_token cancellation;     ///< Same token used by the sequential path.
    const diagnostics::services* destinations; ///< Retained by the blocked coordinator.
    std::array<std::optional<jobs::job_failure>, 64>
        failures{};                       ///< One exclusive result per interval.
    std::atomic<std::size_t> admitted{0}; ///< Actual accepted root/child count, not an estimate.
};

/// @brief Each payload names one exclusive index interval of the privately allocated output.
struct chunk_work
{
    phase_work* owner; ///< Borrowed through the attached parent join.
    std::size_t first; ///< Deterministic original offset.
    std::size_t count; ///< Positive bounded extent.
};

/// @brief A ready CPU body never accesses the live tree or waits on I/O/GPU work.
void run_chunk(jobs::job_context& context, chunk_work& chunk)
{
    diagnostics::operation_measurement scope{*chunk.owner->destinations,
                                             {"ui.phase.range", "ui.cpu"}};
    if (context.stop_requested())
    {
        scope.fail();
        return;
    }

    const auto result =
        chunk.owner->task->run(chunk.first, chunk.count, chunk.owner->cancellation, &context);
    if (const auto* error = result.error_if())
    {
        scope.fail();
        chunk.owner->failures[chunk.first / chunk.owner->grain] = *error;
    }
}

/// @brief Partial child-admission failure still drains every previously attached child.
void run_root(jobs::job_context& context, phase_work*& work)
{
    for (std::size_t first = 0; first < work->count;)
    {
        if (context.stop_requested())
        {
            return;
        }

        const auto count = std::min(work->grain, work->count - first);
        chunk_work chunk{work, first, count};
        if (work->assignment == jobs::range_execution::single_task)
        {
            run_chunk(context, chunk);
            if (work->failures[first / work->grain])
            {
                return;
            }
        }
        else
        {
            const auto child = context.try_spawn(
                jobs::job_label{"ui range " + std::to_string(first), "ui.phase"}, chunk, run_chunk);
            const auto admission = child.admission();
            if (const auto* error = admission.error_if())
            {
                work->failures[first / work->grain] = *error;
                return;
            }

            work->admitted.fetch_add(1, std::memory_order_relaxed);
        }

        first += count;
    }
}
} // namespace

/// @brief Work results are never returned until all admitted payloads and declarations are retired.
frame_status frame_executor::execute(std::string_view name, std::size_t count,
                                     std::size_t output_size, detail::phase_task& task)
{
    if (const auto status = impl_ ? impl_->validate(name) : initial_; !status)
    {
        return status;
    }

    if (count > impl_->limits.max_items || count > impl_->limits.max_output_bytes / output_size)
    {
        return {frame_errc::capacity_exceeded};
    }

    const auto identity = impl_->enter(name);
    const auto& saved = impl_->names[impl_->stats.phases - 1];
    name = {saved.bytes.data(), saved.length};
    const impl::guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {name, "ui.phase"}};
    if (impl_->options.cancellation.stop_requested())
    {
        return impl_->complete(scope, jobs::job_result::success());
    }

    if (count && impl_->memory.get() == std::pmr::null_memory_resource())
    {
        return impl_->complete(
            scope, jobs::job_result::failure(jobs::job_failure{jobs::job_errc::storage_exhausted}));
    }

    task.prepare(impl_->memory, identity);
    if (!count || impl_->options.cancellation.stop_requested())
    {
        return impl_->complete(scope, jobs::job_result::success());
    }

    if (count < impl_->limits.min_parallel_items || count <= impl_->limits.grain ||
        impl_->limits.max_chunks == 1)
    {
        return impl_->complete(scope, task.run(0, count, impl_->options.cancellation, nullptr));
    }

    ++impl_->stats.parallel_phases;
    const auto grain =
        std::max(impl_->limits.grain, count / impl_->limits.max_chunks +
                                          (count % impl_->limits.max_chunks != 0 ? 1U : 0U));
    phase_work work{&task,
                    count,
                    grain,
                    impl_->limits.assignment,
                    impl_->options.cancellation,
                    &impl_->destinations};
    const auto completion =
        impl_->dispatcher.with_options(impl_->options)
            .try_run(jobs::job_label{std::string{name}, "ui.phase"}, &work, run_root);
    if (completion.admission().has_value())
    {
        work.admitted.fetch_add(1, std::memory_order_relaxed);
    }

    auto result = completion.wait_result();
    impl_->stats.admitted_jobs += work.admitted.load(std::memory_order_relaxed);
    for (const auto& failure : work.failures)
    {
        if (failure)
        {
            return impl_->complete(scope, jobs::job_result::failure(*failure));
        }
    }

    return impl_->complete(scope, std::move(result));
}
} // namespace atlas::ui
