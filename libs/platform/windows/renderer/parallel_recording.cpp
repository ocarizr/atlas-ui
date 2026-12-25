/** @file @brief Joined CPU recording and deterministic direct-queue submission. */
#include "native_passes.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::renderer::detail
{
namespace
{
/// @brief Only the first and final ordered lists stamp the frame query pair.
struct query_section
{
    gpu_frame_timer& timer; ///< Frame-owned, stable through the joined recording scope.
    bool first;             ///< Stamp before the first recorded operation.
    bool last;              ///< Resolve after the final operation.
};
#if defined(_MSC_VER)
// Native task instances intentionally occupy separate cache lines; tail padding is required.
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
/// @brief A worker borrows immutable inputs and owns exactly one recording context.
class alignas(64) native_recording_task final : public recording_task
{
  public:
    native_recording_task(native_passes& owner, pass_batch& context,
                          std::span<const resolved_pass> passes, const recording_group& sections,
                          const diagnostics::services& destinations, query_section timing)
        : owner_(owner), context_(context), passes_(passes), sections_(sections),
          destinations_(destinations), timing_(timing)
    {
    } ///< Bind until the executor joins.
  private:
    /// @brief No storage, presentation, queue submission or fence wait enters the worker body.
    bool record() override
    {
        diagnostics::operation_measurement scope{destinations_,
                                                 {"renderer.record.batch", "renderer.cpu_record"},
                                                 timing_.timer.context()};
        if (timing_.first)
        {
            timing_.timer.begin(*context_.commands.Get());
        }

        ID3D12DescriptorHeap* heaps[]{owner_.resources->descriptors.Get()};
        context_.commands->SetDescriptorHeaps(1, heaps);
        for (const auto& section : sections_)
        {
#if ATLAS_PROFILING_ENABLED
            const auto measured = section.pass < gpu_frame_timer::max_passes;
            const auto query = static_cast<std::uint32_t>(section.pass + 1);
            if (measured && section.first)
            {
                timing_.timer.begin(*context_.commands.Get(), query);
            }

#endif
            if (!owner_.record(context_, passes_[section.pass], section))
            {
                scope.fail();
                return false;
            }

#if ATLAS_PROFILING_ENABLED
            if (measured && section.last)
            {
                timing_.timer.end(*context_.commands.Get(), query);
            }
#endif
        }

        if (timing_.last)
        {
            timing_.timer.end(*context_.commands.Get());
        }

        auto measured = SUCCEEDED(context_.commands->Close());
        if (!measured)
        {
            scope.fail();
        }

        return measured;
    }

    native_passes& owner_; ///< Immutable backend services during this joined operation.
    pass_batch& context_;  ///< Exclusive list, allocator and attachment descriptors.
    std::span<const resolved_pass> passes_; ///< Coordinator-validated immutable resource bindings.
    const recording_group& sections_;       ///< Stable contiguous assignment.
    const diagnostics::services& destinations_; ///< Inherited thread-safe diagnostics endpoints.
    query_section timing_; ///< Exclusive start/end query indices in ordered GPU submission.
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
/// @brief Accumulate draw statistics and choose a serial plan when no executor is installed.
auto plan_batches(std::span<const resolved_pass> passes, recording_options options,
                  const recording_executor* executor, std::uint64_t& draws)
{
    if (!executor)
    {
        options.max_batches = 1;
    }

    std::vector<std::size_t> counts;
    counts.reserve(passes.size());
    for (const auto& pass : passes)
    {
        counts.push_back(pass.draws.size());
        draws += pass.draws.size();
    }

    return plan_recording(counts, options);
}
} // namespace

/// @brief Finish every recording task before publishing command lists in original frame order.
result<std::uint64_t, recording_errc>
native_passes::submit(std::span<const resolved_pass> passes, recording_executor* executor,
                      recording_options options, const diagnostics::services& destinations)
{
    using submission = result<std::uint64_t, recording_errc>; ///< Issued queue fence or failure.
    if (resources->context->health().lost())
    {
        return submission::failure(recording_errc::backend_failed);
    }

    std::uint64_t draws = 0;
    const auto planned = plan_batches(passes, options, executor, draws);
    if (const auto* error = planned.error_if())
    {
        return result<std::uint64_t, recording_errc>::failure(*error);
    }

    const auto& groups = *planned.value_if();
    pass_frame frame{resources->memory()};
    const auto begun = begin(frame, groups.size());
    if (const auto* error = begun.error_if())
    {
        return submission::failure(*error);
    }

    frame.timer.prepare(*resources->context, destinations, passes.size(), timings);
    diagnostics::operation_measurement scope{
        destinations, {"renderer.record.join", "renderer.cpu"}, frame.timer.context()};
    std::vector<std::unique_ptr<native_recording_task>> owners;
    std::vector<recording_task*> tasks;
    std::vector<ID3D12CommandList*> lists;
    owners.reserve(groups.size());
    tasks.reserve(groups.size());
    lists.reserve(groups.size());
    for (std::size_t index = 0; index < groups.size(); ++index)
    {
        owners.push_back(std::make_unique<native_recording_task>(
            *this, frame.batches[index], passes, groups[index], destinations,
            query_section{frame.timer, index == 0, index + 1 == groups.size()}));
        tasks.push_back(owners.back().get());
        lists.push_back(frame.batches[index].commands.Get());
    }

    const bool parallel = tasks.size() > 1;
    const auto recorded =
        parallel && executor ? executor->execute(tasks) : tasks.front()->try_run();
    if (const auto* error = recorded.error_if())
    {
        frame.timer.cancel(timings);
        scope.fail();
        return submission::failure(*error);
    }

    for (const auto* task : tasks)
    {
        const auto published = task->outcome();
        if (const auto* error = published.error_if())
        {
            frame.timer.cancel(timings);
            scope.fail();
            return submission::failure(*error);
        }
    }

    if (resources->context->health().lost() || resources->context->next_fence >= UINT64_MAX - 1)
    {
        frame.timer.cancel(timings);
        scope.fail();
        return submission::failure(recording_errc::backend_failed);
    }

    {
        diagnostics::operation_measurement enqueue{
            destinations, {"renderer.queue.submit", "renderer.cpu"}, frame.timer.context()};
        frame.timer.mark_submission();
        resources->context->queue->ExecuteCommandLists(static_cast<UINT>(lists.size()),
                                                       lists.data());
    }
    const auto issued = resources->context->try_signal();
    if (!issued.has_value())
    {
        resources->drain();
        frame.timer.cancel(timings);
        scope.fail();
        return submission::failure(recording_errc::backend_failed);
    }

    frame.fence = *issued.value_if();
    const auto fence = frame.fence;
    pending.push_back(std::move(frame));
    statistics = {static_cast<std::uint32_t>(tasks.size()),
                  parallel ? static_cast<std::uint32_t>(tasks.size()) : 0, draws};
    return submission::success(fence);
}

/// @brief Select the native adapter without creating another queue or scheduler.
std::unique_ptr<pass_backend> make_pass_backend(const std::shared_ptr<resource_backend>& resources,
                                                pass_limits limits)
{
    return std::make_unique<native_passes>(std::static_pointer_cast<native_resources>(resources),
                                           limits);
}
} // namespace atlas::renderer::detail
