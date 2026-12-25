/** @file @brief Joined numeric phases over independent dirty roots on the shared pool. */
#include "layout_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui
{
namespace
{
/// @brief Validate in stable root order after the join, before any downstream stage can read it.
template <typename Branch>
frame_status joined_geometry(const std::pmr::vector<Branch>& branches, const std::stop_token& stop)
{
    if (stop.stop_requested())
    {
        return {frame_errc::cancelled};
    }

    for (const auto& branch : branches)
    {
        if (!branch)
        {
            return {frame_errc::callback_failed};
        }

        if (const auto status = branch->geometry.status(); !status)
        {
            return status;
        }
    }

    return {};
}
} // namespace

/// @brief Every accepted job joins before returning or propagating the original failure.
std::pmr::vector<detail::arrange_output>
layout_engine::impl::evaluate(std::span<const detail::measure_input> pending, layout_rect viewport,
                              const jobs::job_options& options, bool parallel)
{
    std::pmr::vector<detail::measure_output> measured(pending.size(), {}, memory.get());
    std::pmr::vector<detail::arrange_input> arrange_inputs(pending.size(), {}, memory.get());
    std::pmr::vector<detail::arrange_output> arranged(pending.size(), {}, memory.get());
    if (parallel)
    {
        if (frame == std::numeric_limits<std::uint64_t>::max())
        {
            stats.status = {frame_errc::capacity_exceeded};
            return arranged;
        }

        stats.status = frames.begin_frame(++frame, options);
        if (!stats.status)
        {
            return arranged;
        }

        {
            const auto result = frames.run_phase<detail::measure_output>(
                "ui.layout.measure", pending, detail::measure_roots);
            stats.status = result.status();
            stats.admitted_jobs = frames.statistics().admitted_jobs;
            if (!stats.status)
            {
                return arranged;
            }

            std::copy(result.values().begin(), result.values().end(), measured.begin());
            stats.status = joined_geometry(measured, options.cancellation);
            if (!stats.status)
            {
                (void)frames.end_frame();
                return arranged;
            }

            for (std::size_t index = 0; index < measured.size(); ++index)
            {
                arrange_inputs[index] = {measured[index], viewport};
            }

            const auto output = frames.run_phase<detail::arrange_output>(
                "ui.layout.arrange", std::span<const detail::arrange_input>{arrange_inputs},
                detail::arrange_roots);
            stats.status = output.status();
            stats.admitted_jobs = frames.statistics().admitted_jobs;
            if (!stats.status)
            {
                return arranged;
            }

            std::copy(output.values().begin(), output.values().end(), arranged.begin());
            stats.status = frames.end_frame();
        }
    }
    else if (!pending.empty())
    {
        {
            const diagnostics::operation_measurement scope{destinations,
                                                           {"ui.layout.measure", "ui.cpu"}};
            if (pending.size() == 1 && pending[0]->nodes.size() >= limits.min_parallel_nodes &&
                limits.max_chunks > 1 && limits.subtree_grain != 0 &&
                pending[0]->nodes.size() / 2 >= limits.subtree_grain)
            {
                measured[0] = detail::measure_subtrees(pending[0], dispatcher, limits, options,
                                                       stats, destinations);
                if (!stats.status)
                {
                    return arranged;
                }
            }
            else
            {
                detail::measure_roots({pending, measured, 0, options.cancellation});
            }
        }
        stats.status = joined_geometry(measured, options.cancellation);
        if (!stats.status)
        {
            return arranged;
        }

        for (std::size_t index = 0; index < measured.size(); ++index)
        {
            arrange_inputs[index] = {measured[index], viewport};
        }

        {
            const diagnostics::operation_measurement scope{destinations,
                                                           {"ui.layout.arrange", "ui.cpu"}};
            detail::arrange_roots({arrange_inputs, arranged, 0, options.cancellation});
        }
    }

    if (stats.status)
    {
        stats.status = joined_geometry(arranged, options.cancellation);
    }

    return arranged;
}
} // namespace atlas::ui
