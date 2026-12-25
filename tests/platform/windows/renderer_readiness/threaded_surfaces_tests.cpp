/** @file @brief Dedicated graphics coordination while main keeps multiple native windows
 * responsive. */
#include "native_renderer.hpp"
#include <atlas/render_host/render_loop.hpp>
#include <atlas/renderer/renderer.hpp>
#include <atomic>
#include <gtest/gtest.h>
#include <sstream>
#include <thread>

namespace atlas::renderer::tests
{
/// @brief Worker writes results; main reads only after the corresponding release publication/join.
struct surface_observations
{
    std::atomic<std::uint64_t> completed{0}; ///< Last processed identity.
    std::vector<frame_result> primary;       ///< Primary-window outcomes, in frame order.
    std::vector<frame_result> secondary;     ///< Independent secondary-window outcomes.
    std::thread::id graphics_thread;         ///< Creating and destruction coordinator.
};

/// @brief One graphics device with two leased surfaces, neither touching a main-thread facade.
class dual_surface_handler final : public render_host::frame_handler
{
  public:
    dual_surface_handler(const window::presentation_target& first,
                         const window::presentation_target& second, surface_observations& results,
                         const diagnostics::services& destinations)
        : graphics_({adapter_preference::software}, {}, destinations),
          primary_(graphics_, first, {2, false}), secondary_(graphics_, second, {2, false}),
          results_(results)
    {
        results_.graphics_thread = std::this_thread::get_id();
    } ///< Initialize exclusively on render.

    void render(const render_host::frame_snapshot& frame) override
    {
        primary_.resize(frame.window.minimized
                            ? surface_extent{}
                            : surface_extent{frame.window.width, frame.window.height});
        results_.primary.push_back(primary_.render_frame());
        results_.secondary.push_back(secondary_.render_frame());
        results_.completed.store(frame.id, std::memory_order_release);
    } ///< Suspend one surface without starving or closing the other.

    void drain() override
    {
        EXPECT_EQ(results_.graphics_thread, std::this_thread::get_id());
        graphics_.wait_idle();
    } ///< Complete both surfaces before validation.

    void shutdown() override
    {
        EXPECT_EQ(results_.graphics_thread, std::this_thread::get_id());
        EXPECT_EQ(graphics_.debug_error_count(), 0U);
    } ///< Drain before handler destruction and before main releases native windows.
  private:
    device graphics_;                ///< Single queue shared by both surfaces.
    presentation_surface primary_;   ///< Independently resized presentation storage.
    presentation_surface secondary_; ///< Closing this surface does not close primary.
    surface_observations& results_;  ///< Test-owned through joined shutdown.
};

/// @brief Ensure pumping cleanup after assertions or early returns.
class surface_drain
{
  public:
    surface_drain(render_host::render_loop& loop, window::window& first, window::window& second)
        : loop_(loop), first_(first), second_(second)
    {
    } ///< Borrow only within the fixture scope.

    ~surface_drain()
    {
        try
        {
            loop_.stop_and_join(
                [&]
                {
                    pump();
                });
        }
        catch (...)
        {
            std::terminate();
        }
    } ///< Never strand DXGI behind an assertion exit.

    void pump()
    {
        EXPECT_TRUE(first_.poll_events().error.ok());
        EXPECT_TRUE(second_.poll_events().error.ok());
        EXPECT_TRUE(first_.wait_for_events(1).ok());
    } ///< Keep both snapshot channels current.

    bool until(const std::function<bool()>& condition)
    {
        while (!condition())
        {
            if (loop_.finished() || std::chrono::steady_clock::now() > deadline_)
            {
                return false;
            }

            pump();
        }

        return true;
    } ///< Pump within the shared lifecycle budget, without imposing per-frame performance limits.
  private:
    /// @brief Cover native initialization and all frames, leaving room for the 15-second drain
    /// within CTest's 60-second process timeout.
    const std::chrono::steady_clock::time_point deadline_{std::chrono::steady_clock::now() +
                                                          std::chrono::seconds{30}};
    render_host::render_loop& loop_; ///< Dedicated coordinator.
    window::window& first_;          ///< Main-owned window.
    window::window& second_;         ///< Main-owned window.
};

/// @brief Repeated resize/suspend/close preserves responsiveness, surface isolation and thread
/// ownership.
TEST(renderer_readiness, threaded_multi_surface_lifecycle_soak)
{
    window::window primary{{"Primary", 240, 180, false}}, secondary{{"Secondary", 240, 180, false}};
    ASSERT_TRUE(primary.valid());
    ASSERT_TRUE(secondary.valid());
    const auto first = primary.share_presentation(), second = secondary.share_presentation();
    auto capture = std::make_shared<diagnostics::profiler>();
    surface_observations results;
    render_host::render_loop loop{[&]
                                  {
                                      return std::make_unique<dual_surface_handler>(
                                          first, second, results,
                                          diagnostics::services{{}, capture});
                                  },
                                  {},
                                  {{}, capture}};
    surface_drain cleanup{loop, primary, secondary};
    for (std::uint64_t frame = 1; frame <= 32; ++frame)
    {
        ASSERT_TRUE(primary
                        .resize(240 + static_cast<std::uint32_t>(frame % 4) * 16,
                                180 + static_cast<std::uint32_t>(frame % 3) * 8)
                        .ok());
        auto state = primary.poll_events();
        state.minimized = frame % 5 == 0;
        if (frame == 16)
        {
            ASSERT_TRUE(secondary.request_close().ok());
        }

        ASSERT_TRUE(loop.try_submit({frame, state}));
        const bool completed = cleanup.until(
            [&]
            {
                return results.completed.load(std::memory_order_acquire) >= frame;
            });
        const auto counts = loop.statistics();
        ASSERT_TRUE(completed) << "Requested frame " << frame << ", last processed "
                               << results.completed.load(std::memory_order_acquire) << ", queued "
                               << counts.queued << ", failed " << counts.failed << ", discarded "
                               << counts.discarded << ", render coordinator finished "
                               << loop.finished();
    }

    loop.stop_and_join(
        [&]
        {
            cleanup.pump();
        });
    EXPECT_NE(results.graphics_thread, std::this_thread::get_id());
    EXPECT_EQ(loop.statistics().completed, 32U);
    EXPECT_LE(loop.statistics().peak_queued, 2U);
    EXPECT_EQ(results.primary[4], frame_result::suspended);
    EXPECT_EQ(results.primary.back(), frame_result::presented);
    EXPECT_EQ(results.secondary.back(), frame_result::surface_closed);
    std::ostringstream trace;
    EXPECT_TRUE(capture->write_chrome_trace(trace));
    EXPECT_EQ(trace.str().find("render_host.frame") != std::string::npos,
              diagnostics::instrumentation_enabled);
    EXPECT_EQ(capture->statistics().errors, 0U);
}

/// @brief One isolated WARP device per phase. Only the joined owner reads these observations.
struct removal_record
{
    render_host::loop_phase phase; ///< First worker operation that must report terminal loss.
    std::thread::id worker{};      ///< Native device owner.
    bool removed = false;   ///< Distinguish injection from unrelated initialization failures.
    int drains = 0;         ///< A failed submission must still reach explicit drain.
    int shutdowns = 0;      ///< Drain failure must still reach shutdown.
    bool destroyed = false; ///< Completed handler destruction, excluding constructor failure.
};

/// @brief Exercise real device loss at initialization, submission, GPU drain and final teardown.
class removal_handler final : public render_host::frame_handler
{
  public:
    removal_handler(const window::presentation_target& target, removal_record& record)
        : surface_(graphics_, target, {2, false}), record_(record)
    {
        record_.worker = std::this_thread::get_id();
        remove_at(render_host::loop_phase::factory);
    } ///< The partially constructed surface must also release its lease before join.

    ~removal_handler() override
    {
        EXPECT_EQ(record_.worker, std::this_thread::get_id());
        record_.destroyed = true;
    } ///< Native members tear down on their creating thread.

    void render(const render_host::frame_snapshot&) override
    {
        EXPECT_EQ(surface_.render_frame(), frame_result::presented);
        remove_at(render_host::loop_phase::render);
    } ///< Lose the device after submitting real work.

    void drain() override
    {
        ++record_.drains;
        remove_at(render_host::loop_phase::drain);
        graphics_.wait_idle();
    } ///< A previous render loss makes this operation fail too.

    void shutdown() override
    {
        ++record_.shutdowns;
        remove_at(render_host::loop_phase::shutdown);
    } ///< The host invokes shutdown even after an unsuccessful wait.

  private:
    void remove_at(render_host::loop_phase phase)
    {
        EXPECT_EQ(record_.worker, std::this_thread::get_id());
        if (phase != record_.phase)
        {
            return;
        }

        auto native = std::static_pointer_cast<detail::native_device>(
            detail::device_access::retain(graphics_));
        detail::com_ptr<ID3D12Device5> removable;
        ASSERT_TRUE(SUCCEEDED(native->gpu.As(&removable)));
        // Remove only an idle WARP device. A software rasterizer may still be writing
        // the presented surface after the CPU handler returns from render_frame().
        graphics_.wait_idle();
        removable->RemoveDevice();
        record_.removed = graphics_.status().lost();
        graphics_.wait_idle();
        FAIL() << "A removed device must reject a GPU wait";
    } ///< Only the software device created by this test is removed.

    device graphics_{{adapter_preference::software, debug_validation::disabled}}; ///< Local WARP.
    presentation_surface surface_; ///< Retains the main-thread presentation endpoint.
    removal_record& record_;       ///< Stable until after joined shutdown.
};

/// @brief Each case owns its window and coordinator until native teardown is complete.
class threaded_device_loss : public ::testing::TestWithParam<render_host::loop_phase>
{
};

/// @brief Check phase precedence, packet accounting and lease release before loop destruction.
TEST_P(threaded_device_loss, joins_and_releases_the_window_after_device_removal)
{
    auto target = std::make_unique<window::window>(window::window_options{"Loss", 96, 64, false});
    ASSERT_TRUE(target->valid());
    removal_record record{GetParam()};
    render_host::render_loop loop{[lease = target->share_presentation(), &record]
                                  {
                                      return std::make_unique<removal_handler>(lease, record);
                                  }};
    const bool initialized = GetParam() != render_host::loop_phase::factory;
    if (initialized)
    {
        EXPECT_TRUE(loop.try_submit({17, target->poll_events()}));
    }

    const auto result = loop.try_stop_and_join(
        [&]
        {
            EXPECT_TRUE(target->poll_events().error.ok());
            EXPECT_TRUE(target->wait_for_events(1).ok());
        });
    target.reset();
    EXPECT_TRUE(loop.finished());
    ASSERT_TRUE(record.removed);
    ASSERT_NE(result.error_if(), nullptr);
    EXPECT_EQ(result.error_if()->phase, GetParam());
    const bool render_failed = GetParam() == render_host::loop_phase::render;
    EXPECT_EQ(result.error_if()->frame_id, render_failed ? 17U : 0U);
    EXPECT_EQ(record.drains, initialized ? 1 : 0);
    EXPECT_EQ(record.shutdowns, initialized ? 1 : 0);
    EXPECT_EQ(record.destroyed, initialized);
    EXPECT_NE(record.worker, std::this_thread::get_id());
    const auto counts = loop.statistics();
    EXPECT_EQ(counts.accepted, initialized ? 1U : 0U);
    EXPECT_EQ(counts.failed, render_failed ? 1U : 0U);
    EXPECT_EQ(counts.queued, 0U);
    EXPECT_EQ(counts.discarded, 0U);
    EXPECT_EQ(counts.accepted, counts.failed + counts.completed);
}

INSTANTIATE_TEST_SUITE_P(warp, threaded_device_loss,
                         ::testing::Values(render_host::loop_phase::factory,
                                           render_host::loop_phase::render,
                                           render_host::loop_phase::drain,
                                           render_host::loop_phase::shutdown));
} // namespace atlas::renderer::tests
