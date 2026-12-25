/** @file @brief One bounded attached frontier joins before coordinator-only ancestor reduction. */
#include "layout_partition.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atomic>

namespace atlas::ui::detail
{
namespace
{
struct measure_work
{
    measured_branch*
        result; ///< Owner retains the one mutable output until the complete root joins.
    std::span<const measure_interval> ranges;  ///< Stable bounded disjoint intervals.
    std::stop_token stop;                      ///< Shared cooperative calculation token.
    const diagnostics::services* destinations; ///< Owner retains optional diagnostic services.
    jobs::range_execution assignment; ///< Keep the dependency frontier and select only assignment.
    std::atomic<jobs::job_errc> error{
        jobs::job_errc::not_ready};       ///< Deferred rejection from a worker.
    std::atomic<std::size_t> admitted{0}; ///< Actual accepted root/child task count.
}; ///< Borrowed descriptors do not copy the tree or retain per-job shared_ptr control blocks.

/// @brief One capture-free exclusive range descriptor, retained through attached completion.
struct measure_chunk
{
    measure_work* owner;       ///< Borrowed through attached root lifetime.
    measure_interval interval; ///< Exclusive desired-output interval.
};

/// @brief All child dependencies are inside this complete forest; no worker waits on another.
void run_measure_chunk(jobs::job_context& context, measure_chunk& chunk)
{
    auto& work = *chunk.owner;
    const diagnostics::operation_measurement scope{*work.destinations,
                                                   {"ui.layout.subtree", "ui.cpu"}};
    const auto nodes = std::span{work.result->source->nodes};
    const auto output = std::span{work.result->desired}.subspan(
        chunk.interval.first, chunk.interval.last - chunk.interval.first);
    auto access = context.try_access(
        {jobs::memory_access{nodes.data(), nodes.size_bytes(), jobs::access_mode::read},
         jobs::memory_access{output.data(), output.size_bytes(), jobs::access_mode::write}});
    if (const auto* error = access.error_if())
    {
        work.error.store(error->code);
        return;
    }

    if (context.stop_requested())
    {
        return;
    }

    measure_nodes(*work.result, output, work.stop);
}

/// @brief Partial admission failure still joins every accepted child through the root handle.
void run_measure_root(jobs::job_context& context, measure_work*& work)
{
    for (const auto interval : work->ranges)
    {
        if (context.stop_requested())
        {
            return;
        }

        if (work->assignment == jobs::range_execution::single_task)
        {
            measure_chunk chunk{work, interval};
            run_measure_chunk(context, chunk);
        }
        else
        {
            const auto child = context.try_spawn({"ui.layout.subtree", "ui.cpu"},
                                                 measure_chunk{work, interval}, run_measure_chunk);
            const auto admission = child.admission();
            if (const auto* failure = admission.error_if())
            {
                work->error.store(failure->code);
                return;
            }

            work->admitted.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

/// @brief Coordinator wait only: original child/admission failures propagate after attached
/// cleanup.
frame_status join_measure(measure_work& work, const jobs::job_dispatcher& dispatcher,
                          const jobs::job_options& options)
{
    auto completion = dispatcher.with_options(options).try_run({"ui.layout.measure", "ui.phase"},
                                                               &work, run_measure_root);
    const auto admission = completion.admission();
    if (const auto* failure = admission.error_if())
    {
        return frame_status::from_job(*failure);
    }

    work.admitted.fetch_add(1, std::memory_order_relaxed);
    const diagnostics::operation_measurement scope{*work.destinations,
                                                   {"ui.layout.join", "ui.phase"}};
    const auto outcome = completion.wait_result();
    if (const auto* failure = outcome.error_if())
    {
        return frame_status::from_job(*failure);
    }

    if (const auto code = work.error.load(); code != jobs::job_errc::not_ready)
    {
        return frame_status::from_job(jobs::job_failure{code});
    }

    return {};
}
} // namespace

/// @brief The frontier is a nonblocking dependency cut; ancestors read children only after join.
measure_output measure_subtrees(measure_input source, const jobs::job_dispatcher& dispatcher,
                                const layout_limits& limits, const jobs::job_options& options,
                                layout_statistics& stats, const diagnostics::services& destinations)
{
    const auto plan = [&]
    {
        const diagnostics::operation_measurement scope{destinations, {"ui.layout.plan", "ui.cpu"}};
        return partition_measure(*source, limits, options.cancellation);
    }();
    if (options.cancellation.stop_requested())
    {
        stats.status = {frame_errc::cancelled};
        return {};
    }

    stats.scheduling_bytes = plan.ends.capacity() * sizeof(std::uint32_t) +
                             plan.ranges.capacity() * sizeof(measure_interval);
    if (plan.ranges.size() < 2)
    {
        return measure_layout(std::move(source), options.cancellation);
    }

    auto result = std::make_shared<measured_branch>(std::move(source));
    stats.subtree_ranges = plan.ranges.size();
    for (const auto range : plan.ranges)
    {
        stats.subtree_nodes += range.last - range.first;
    }

    measure_work work{result.get(), plan.ranges, options.cancellation, &destinations,
                      limits.assignment};
    stats.status = join_measure(work, dispatcher, options);
    stats.admitted_jobs += work.admitted.load(std::memory_order_relaxed);
    if (!stats.status || options.cancellation.stop_requested())
    {
        if (stats.status)
        {
            stats.status = {frame_errc::cancelled};
        }

        return {};
    }

    const diagnostics::operation_measurement scope{destinations,
                                                   {"ui.layout.measure.parents", "ui.cpu"}};
    auto range = plan.ranges.rbegin();
    for (auto position = result->source->nodes.size(); position != 0;)
    {
        if (range != plan.ranges.rend() && position == range->last)
        {
            position = range->first;
            ++range;
        }
        else
        {
            measure_node(*result, --position, options.cancellation);
        }
    }

    return result;
}
} // namespace atlas::ui::detail
