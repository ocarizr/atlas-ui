/** @file @brief Keep a presented generation alive across field changes and full replacement. */
#include "../presentation/census.hpp"
#include "../ui_content/generation_workload.hpp"
#include <atlas/jobs/job_system.hpp>
#include <optional>

namespace
{
using namespace atlas;
using namespace atlas::ui_content::benchmarks;

/// @brief Compare identical three-element cells with either retained or replaced identities.
bool measure(const jobs::job_dispatcher& workers, std::size_t count, change edit)
{
    std::shared_ptr<benchmarks::probe_resource> memory;
    ui::layout_snapshot previous;
    ui::paint_snapshot painted;
    std::array<std::optional<presentation::census>, 2> windows;
    {
        workload scene{workers, count, true};
        if (!scene.ready || scene.tree.size() != 1 + count * 3 ||
            scene.packet.quads().size() != count)
        {
            return false;
        }

        memory = scene.memory;
        for (std::size_t i = 0; i < windows.size(); ++i)
        {
            const auto old = scene.cells();
            if (old.size() != count)
            {
                return false;
            }

            previous = scene.geometry;
            painted = scene.packet;
            const auto base = memory->live.load();
            memory->reset();
            auto& window = windows[i].emplace();
            const auto frame = i + 2;
            const bool changed = scene.update_source(frame, edit);
            const auto generation_peak = memory->peak.load();
            memory->reset();
            const bool updated = changed && scene.prepare(frame);
            const auto counts = window.close();
            const auto peak = memory->peak.load();
            const auto overlap = memory->live.load();
            if (!updated || scene.packet.quads().size() != count ||
                painted.quads().size() != count || scene.tree.size() != 1 + count * 3 ||
                !presentation::within_budget("generation PMR", generation_peak,
                                             1'800'000 + count * 2500) ||
                !presentation::within_budget("prepared frame PMR", peak, 760'000 + count * 5000) ||
                !presentation::within_budget("update allocations", counts.peak,
                                             550'000 + count * 800))
            {
                return false;
            }

            for (const auto cell : old)
            {
                if (!previous.find(cell) || scene.tree.contains(cell) != (edit == change::fields))
                {
                    return false;
                }
            }

            std::cout << count << ',' << (edit == change::replacement) << ',' << i << ',' << base
                      << ',' << generation_peak << ',' << peak << ',' << overlap << ','
                      << counts.calls << ',' << counts.requested << ',' << counts.peak << ','
                      << counts.live << ',' << window.elapsed;
            if (!i)
            {
                previous = {};
                painted = {};
                std::cout << ',' << memory->live.load() << '\n';
                if (memory->live >= overlap ||
                    !presentation::within_budget("previous output", overlap - memory->live,
                                                 count * 576))
                {
                    return false;
                }
            }
        }
    }
    std::cout << ',' << memory->live.load() << '\n';
    if (!memory->live || painted.quads().size() != count)
    {
        return false;
    }

    previous = {};
    painted = {};
    for (const auto& window : windows)
    {
        if (!window || !window->balanced())
        {
            return false;
        }
    }

    return !memory->live;
}
} // namespace

/// @brief Each policy starts with a new owner but borrows the same two workers.
int main()
{
    jobs::job_system pool{2};
    if (!pool.initialization().has_value())
    {
        return 1;
    }

    std::cout << "cells,replace,repeat,base,generation_peak,frame_peak,overlap,calls,requested,"
                 "peak,live,us,after_release_or_teardown\n";
    for (const auto count : {16U, 128U})
    {
        if (!measure(pool.dispatcher(), count, change::fields) ||
            !measure(pool.dispatcher(), count, change::replacement))
        {
            std::cerr << "Generation measurement failed at " << count << " cells\n";
            return 1;
        }
    }

    return pool.try_shutdown().has_value() ? 0 : 1;
}
