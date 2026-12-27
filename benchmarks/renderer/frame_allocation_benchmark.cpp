/** @file @brief Frame snapshot and submission allocation census before storage optimizations. */
#include "../jobs/allocation_counter.hpp"
#include "recording_workload.hpp"
#include <algorithm>
#include <atlas/renderer/passes.hpp>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string_view>

namespace
{
using namespace atlas::renderer;

/// @brief Disable the process-wide census before returning to the caller.
struct census
{
    /// @brief Start an isolated synchronous allocation window.
    census()
    {
        atlas::jobs::workloads::begin_allocation_counting();
    }

    /// @brief Close the window after successful and rejected operations.
    ~census()
    {
        (void)atlas::jobs::workloads::end_allocation_counting();
    }
};

/// @brief One observation; output and sample storage are outside the census window.
struct sample
{
    double microseconds; ///< CPU wall time, excluding explicit fence waits.
    atlas::jobs::workloads::allocation_counts allocations; ///< Successful C++ requests.
};

/// @brief Measure one synchronous operation without counting reporting allocations.
template <typename Operation> sample observe(Operation operation)
{
    const census counting;
    const auto start = std::chrono::steady_clock::now();
    operation();
    const auto end = std::chrono::steady_clock::now();
    const auto allocations = atlas::jobs::workloads::end_allocation_counting();
    return {std::chrono::duration<double, std::micro>(end - start).count(), allocations};
}

/// @brief Report independent medians from seven samples after two warmups.
void report(std::string_view phase, std::string_view update, std::size_t draws, std::size_t passes,
            const std::vector<sample>& samples)
{
    std::vector<double> times;
    std::vector<std::uint64_t> calls;
    std::vector<std::uint64_t> bytes;
    for (const auto& value : samples)
    {
        times.push_back(value.microseconds);
        calls.push_back(value.allocations.calls);
        bytes.push_back(value.allocations.requested_bytes);
    }

    std::sort(times.begin(), times.end());
    std::sort(calls.begin(), calls.end());
    std::sort(bytes.begin(), bytes.end());
    std::cout << phase << ',' << update << ',' << draws << ',' << passes << ',' << times[3] << ','
              << calls[3] << ',' << bytes[3] << '\n';
}

/// @brief Deterministic dirty workloads modify tint without changing topology or draw order.
void update_draws(std::vector<pass_description>& passes, std::string_view update,
                  unsigned iteration)
{
    const float value = iteration % 2 == 0 ? 0.5F : 1.0F;
    if (update == "sparse")
    {
        passes.back().draws.back().tint[0] = value;
    }
    else if (update == "full")
    {
        for (auto& pass : passes)
        {
            for (auto& draw : pass.draws)
            {
                draw.tint[0] = value;
            }
        }
    }
}

/// @brief Measure temporary storage and checked rejection of a late invalid draw.
bool measure_rejection(const std::vector<pass_description>& descriptions, std::size_t draws,
                       pass_renderer& renderer)
{
    auto invalid = descriptions;
    invalid.back().draws.back().vertex_count = 2;
    const auto snapshot = frame_plan::try_create(invalid);
    if (!snapshot.has_value())
    {
        return false;
    }

    const auto& frame = *snapshot.value_if();
    std::vector<sample> samples;
    for (unsigned iteration = 0; iteration < 9; ++iteration)
    {
        bool rejected = false;
        const auto result = observe(
            [&]
            {
                const auto outcome = renderer.try_submit(frame);
                const auto* error = outcome.error_if();
                rejected = error && *error == recording_errc::rejected_frame;
            });
        if (!rejected)
        {
            std::cerr << "late invalid draw was accepted" << '\n';
            return false;
        }

        if (iteration >= 2)
        {
            samples.push_back(result);
        }
    }

    report("reject_late", "invalid", draws, descriptions.size(), samples);
    return true;
}

/// @brief Count construction separately from cheap immutable sharing and full native submission.
bool measure(std::vector<pass_description> descriptions, std::size_t draws, pass_renderer* renderer,
             resource_store* resources, bool verify_storage = false)
{
    for (const auto update : {"unchanged", "sparse", "full"})
    {
        std::vector<sample> snapshots;
        std::vector<sample> shares;
        std::vector<sample> submissions;
        auto planned = frame_plan::try_create(descriptions);
        if (!planned.has_value())
        {
            return false;
        }

        auto frame = std::move(*planned.value_if());
        for (unsigned iteration = 0; iteration < 9; ++iteration)
        {
            update_draws(descriptions, update, iteration);
            bool copied = false;
            const auto snapshot = observe(
                [&]
                {
                    auto updated = frame_plan::try_create(descriptions);
                    if (updated.has_value())
                    {
                        frame = std::move(*updated.value_if());
                        copied = true;
                    }
                });
            if (!copied || snapshot.allocations.calls < descriptions.size() + 2 ||
                snapshot.allocations.requested_bytes < draws * sizeof(draw_packet))
            {
                std::cerr << "snapshot census missed nested description copies" << '\n';
                return false;
            }

            // The shared owner remains observable after the census, preventing elision.
            std::optional<frame_plan> shared;
            const auto share = observe(
                [&]
                {
                    shared.emplace(frame);
                });
            if (!shared || share.allocations.calls != 0 ||
                shared->passes().data() != frame.passes().data() ||
                frame.passes().back().draws.data() == descriptions.back().draws.data())
            {
                std::cerr << "frame snapshot ownership contract violated" << '\n';
                return false;
            }

            sample submission{};
            if (renderer)
            {
                if (!renderer->try_collect().has_value() || !resources->try_collect().has_value())
                {
                    return false;
                }

                std::optional<completion_token> done;
                submission = observe(
                    [&]
                    {
                        const auto outcome = renderer->try_submit(frame);
                        if (const auto* token = outcome.value_if())
                        {
                            done = *token;
                        }
                    });
                if (!done || !resources->try_wait(*done).has_value())
                {
                    return false;
                }

                if (verify_storage &&
                    submission.allocations.requested_bytes > draws * sizeof(draw_packet))
                {
                    std::cerr << "submission exceeds borrowed-description storage budget" << '\n';
                    return false;
                }
            }

            if (iteration >= 2)
            {
                snapshots.push_back(snapshot);
                shares.push_back(share);
                submissions.push_back(submission);
            }
        }

        report("snapshot", update, draws, descriptions.size(), snapshots);
        report("share", update, draws, descriptions.size(), shares);
        if (renderer)
        {
            report("submit", update, draws, descriptions.size(), submissions);
        }
    }

    return !renderer || measure_rejection(descriptions, draws, *renderer);
}

/// @brief Repeated triangle packets isolate frame size from GPU resource creation.
std::vector<pass_description> descriptions(std::size_t draws, std::size_t passes,
                                           texture_handle target, draw_packet packet)
{
    auto result = std::vector<pass_description>(passes);
    for (std::size_t index = 0; index < passes; ++index)
    {
        result[index].color.target = target;
        result[index].color.load = index == 0 ? load_action::clear : load_action::load;
        result[index].draws.assign(draws / passes, packet);
    }

    return result;
}

/// @brief Run the same shape matrix with or without native validation/recording/submission.
bool matrix(pass_renderer* renderer, resource_store* resources, texture_handle target,
            draw_packet packet)
{
    for (const auto passes : {std::size_t{1}, std::size_t{8}})
    {
        for (const auto draws : {std::size_t{64}, std::size_t{1024}, std::size_t{16384}})
        {
            if (!measure(descriptions(draws, passes, target, packet), draws, renderer, resources))
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace

/// @brief Manual benchmark; native runs fail explicitly when the backend is unavailable.
int main(int argc, char** argv)
{
    if (argc != 2 ||
        (std::string_view{argv[1]} != "--warp" && std::string_view{argv[1]} != "--verify-storage" &&
         std::string_view{argv[1]} != "--snapshot-only"))
    {
        std::cerr
            << "usage: atlas_renderer_frame_benchmark <--warp|--snapshot-only|--verify-storage>\n";
        return 1;
    }

    if (!atlas::jobs::workloads::verify_allocation_counter())
    {
        std::cerr << "allocation counter verification failed\n";
        return 1;
    }

    std::cout
        << "compiler=" << ATLAS_BENCHMARK_COMPILER << "; mode=" << argv[1]
        << "; samples=7; warmups=2; sequential; debug_layer=off\n"
        << "phase,update,draws,passes,median_cpu_us,median_cpp_calls,median_requested_bytes\n";
    if (std::string_view{argv[1]} == "--snapshot-only")
    {
        return matrix(nullptr, nullptr, {}, {}) ? 0 : 1;
    }

    device_options options;
    options.debug = debug_validation::disabled;
    options.adapter = adapter_preference::software;
    const auto selected = device::try_create(options);
    if (!selected.has_value())
    {
        std::cerr << "software adapter unavailable\n";
        return 1;
    }

    auto& graphics = **selected.value_if();
    const auto info = graphics.try_info();
    atlas::renderer_jobs::benchmarks::workload work;
    if (!info.has_value() || !work.initialize(graphics, {4, 8, 16384, 2, 1}))
    {
        std::cerr << "frame workload initialization failed\n";
        return 1;
    }

    draw_packet packet;
    packet.pipeline = work.pipeline;
    packet.vertices = work.geometry;
    packet.vertex_count = 3;
    std::cout << "adapter=" << info.value_if()->adapter_name << '\n';
    const auto passed =
        std::string_view{argv[1]} == "--verify-storage"
            ? measure(descriptions(16384, 8, work.target, packet), 16384, work.renderer.get(),
                      work.resources.get(), true)
            : matrix(work.renderer.get(), work.resources.get(), work.target, packet);
    const auto drained = graphics.try_wait_idle();
    return passed && drained.has_value() ? 0 : 1;
}
