/** @file @brief Measure queued immutable frame plans while the consumer holds one frame. */
#include "../jobs_diagnostics/memory_counter.hpp"
#include <atlas/render_host/render_loop.hpp>
#include <atlas/renderer/passes.hpp>
#include <iostream>
#include <semaphore>
#include <thread>

namespace atlas::renderer_jobs::benchmarks
{
/// @brief Run offscreen recording and content probes with the software adapter.
bool audit_warp();

namespace
{
using namespace jobs_diagnostics::benchmarks;
using channel = render_host::frame_channel<renderer::frame_plan>; ///< Typed immutable queue.

/// @brief Coordinator remains blocked until the producer snapshots full queue ownership.
struct checkpoint
{
    std::binary_semaphore ready{0}, entered{0}, resume{0}; ///< Factory, first frame and release.
    std::size_t processed{};                               ///< Read only after join.
};

/// @brief Observe every plan in FIFO order, keeping the first one active during saturation.
class consumer final : public channel::handler
{
  public:
    explicit consumer(checkpoint& state) : state_(state)
    {
        state_.ready.release();
    } ///< Notify after allocating the handler.

    bool render(const channel::snapshot& frame) noexcept override
    {
        if (!state_.processed)
        {
            state_.entered.release();
            if (!state_.resume.try_acquire_for(std::chrono::seconds{15}))
            {
                return false;
            }
        }

        ++state_.processed;
        return frame.id == state_.processed && frame.content &&
               frame.content->passes().front().draws.size() == 1024;
    } ///< Verify payload lifetime on the render thread.
  private:
    checkpoint& state_; ///< Lives through joined shutdown.
};

/// @brief Compare rebuilding the same description with sharing one immutable snapshot.
bool measure_queue(std::size_t capacity, bool share)
{
    std::array<renderer::pass_description, 1> source{};
    source.front().draws.resize(1024);
    checkpoint state;
    const auto setup = begin_memory_census();
    std::size_t plans{};
    {
        channel::loop loop{[&]() noexcept
                           {
                               return std::make_unique<consumer>(state);
                           },
                           {capacity, 30000}};
        if (!setup || !state.ready.try_acquire_for(std::chrono::seconds{5}))
        {
            return false;
        }

        pause_memory_census();
        const auto fixed = read_memory_census(setup);
        plans = begin_memory_census();
        auto initial = std::make_shared<const renderer::frame_plan>(source);
        const auto single = read_memory_census(plans);
        bool valid = plans && single.live && loop.try_submit({1, {}, initial}) &&
                     state.entered.try_acquire_for(std::chrono::seconds{5});
        for (std::size_t i = 0; valid && i < capacity; ++i)
        {
            valid = loop.try_submit(
                {i + 2,
                 {},
                 share ? initial : std::make_shared<const renderer::frame_plan>(source)});
        }

        initial.reset();
        const auto full = read_memory_census(plans);
        auto extra = std::make_shared<const renderer::frame_plan>(source);
        const bool refused = valid && !loop.try_submit({capacity + 2, {}, extra});
        extra.reset();
        const auto after = read_memory_census(plans);
        pause_memory_census();
        const auto queued = loop.statistics().queued;
        state.resume.release();
        const auto joined = loop.try_stop_and_join(
            []() noexcept
            {
                std::this_thread::yield();
            });
        const auto drained = read_memory_census(plans);
        std::cout << capacity << ',' << share << ',' << fixed.live << ',' << single.live << ','
                  << full.live << ',' << after.peak << ',' << drained.calls << ',' << drained.frees
                  << ',' << drained.requested << ',' << drained.live << '\n';
        if (!valid || !refused || queued != capacity || !joined.has_value() ||
            state.processed != capacity + 1 ||
            full.live != single.live * (share ? 1 : capacity + 1) || after.live != full.live ||
            after.peak > full.live + single.peak || drained.live || drained.calls != drained.frees)
        {
            return false;
        }
    }
    const auto closed = read_memory_census(setup);
    return closed.live == 0 && closed.calls == closed.frees;
}
} // namespace
} // namespace atlas::renderer_jobs::benchmarks

/// @brief Keep the CPU-only handoff check runnable without a graphics device.
int main(int argc, char** argv)
{
    using namespace atlas::renderer_jobs::benchmarks;
    if (argc == 2 && std::string_view{argv[1]} == "--warp")
    {
        return audit_warp() ? 0 : 1;
    }

    if (argc != 1)
    {
        return 2;
    }

    std::cout << "capacity,shared,setup,single,full,reject_peak,calls,frees,requested,drained\n";
    for (const auto capacity : {1U, 8U})
    {
        if (!measure_queue(capacity, false) || !measure_queue(capacity, true))
        {
            return 1;
        }
    }

    return 0;
}
