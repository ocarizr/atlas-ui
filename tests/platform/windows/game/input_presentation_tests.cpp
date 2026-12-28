/** @file @brief Replay window input through the game bridge, UI and software graphics. */
#include "graphics_handler.hpp"
#include "input_adapter.hpp"
#include "project_text.hpp"
#include <Windows.h>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <chrono>
#include <gtest/gtest.h>
#include <semaphore>

namespace atlas::application::tests
{
namespace
{
/// @brief Clicking focuses the button. The matching keyboard release changes its color.
class button final : public ui::input_handler
{
  public:
    ui::event_response on_event(const ui::routed_event& event,
                                ui::command_buffer& commands) override
    {
        if (event.kind == ui::event_kind::pointer_down)
        {
            return {.focus = true};
        }

        if (event.kind == ui::event_kind::activate)
        {
            return {.rejected = !commands.set(event.target, ui::property::paint_red, 0.f, 1) ||
                                !commands.set(event.target, ui::property::paint_green, 1.f, 1)};
        }

        return {};
    } ///< Record only validated writes at the owner boundary.
};

/// @brief One isolated hidden window per test and process, without global input injection.
class game_input_presentation : public ::testing::Test
{
  protected:
    const std::string title =
        "Frame replay " + std::to_string(GetCurrentProcessId()); ///< Local caption.
    window::window window{
        {title, 320, 180, false}}; ///< Owner must outlive all presentation leases.
    HWND handle{};                 ///< Borrow for deterministic message dispatch on this thread.
    jobs::job_system workers{2};   ///< Join after every graphics consumer.

    void SetUp() override
    {
        ASSERT_TRUE(window.valid());
        const std::wstring caption{title.begin(), title.end()};
        handle = FindWindowW(L"atlas_presentation_window", caption.c_str());
        ASSERT_NE(handle, nullptr);
    } ///< Only this process receives the replay.

    /// @brief Verify the physical coverage of an opaque green button after its fence.
    void check_pixels(const ui::paint_snapshot& packet, const window::window_state& state)
    {
        renderer::device gpu{{renderer::adapter_preference::software}};
        renderer::resource_store resources{gpu};
        renderer::pass_renderer passes{resources};
        const auto adapter = ui_renderer::paint_renderer::create(resources, passes);
        ASSERT_TRUE(adapter.has_value());
        const auto image = resources.try_create_texture(
            {state.width, state.height, renderer::texture_role::color_target});
        ASSERT_TRUE(image.has_value());
        const auto target = *image.value_if();
        const auto done =
            (*adapter.value_if())->submit(packet, target, {state.width, state.height});
        ASSERT_TRUE(done.has_value());
        ASSERT_TRUE(resources.try_wait(*done.value_if()).has_value());
        const auto pixels = resources.try_readback(target);
        ASSERT_TRUE(pixels.has_value());
        const auto& rgba = *pixels.value_if();
        ASSERT_EQ(rgba.size(), state.width * state.height * 4U);
        const auto last = (47U * state.width + 79U) * 4U;
        EXPECT_EQ(rgba[last], std::byte{0});
        EXPECT_EQ(rgba[last + 1], std::byte{255});
        EXPECT_NE(rgba[last + 5], std::byte{255});
        EXPECT_NE(rgba[last + 4U * state.width + 1], std::byte{255});
        EXPECT_TRUE(resources.try_release(target).has_value());
        EXPECT_TRUE(gpu.try_wait_idle().has_value());
        const auto errors = gpu.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0U);
    }

    /// @brief Replay a two-times monitor transition without depending on the desktop's DPI.
    void replay_click()
    {
        RECT bounds{};
        ASSERT_TRUE(GetWindowRect(handle, &bounds));
        SendMessageW(handle, WM_DPICHANGED, MAKEWPARAM(192, 192),
                     reinterpret_cast<LPARAM>(&bounds));
        ASSERT_TRUE(window.resize(640, 360).ok());
        // (60,36) hits the logical 40x24 button only after physical-to-logical conversion.
        SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(60, 36));
        SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(60, 36));
        SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
        SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
        SendMessageW(handle, WM_KEYUP, VK_RETURN, 0);
    }
};

/// @brief Windows commits UTF-16 pairs as one scalar before forwarding BMP input.
TEST_F(game_input_presentation, RoutesCommittedUnicodeToTextBox)
{
    SendMessageW(handle, WM_CHAR, 0xd83d, 0);
    SendMessageW(handle, WM_CHAR, 0xde42, 0);
    SendMessageW(handle, WM_CHAR, 0x65e5, 0);
    const auto native = window.take_input();
    ASSERT_TRUE(native.has_value());
    ui_input_batch bridge{nullptr};
    ASSERT_EQ(bridge.collect(native.value_if()->values(), 1), input::input_status::ok);
    ui::text_box field{{}};
    for (const auto& packet : bridge.values())
    {
        if (packet.kind == ui::input_kind::text_input)
        {
            ASSERT_TRUE(field.append(packet.key));
        }
    }

    EXPECT_EQ(field.entry().value(), "🙂日");
}

/// @brief Candidate confirmation belongs to the native IME and must not commit the field.
TEST_F(game_input_presentation, TextBoxImeOwnsConfirmation)
{
    SendMessageW(handle, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(handle, WM_IME_ENDCOMPOSITION, 0, 0);
    const auto native = window.take_input();
    ASSERT_TRUE(native.has_value());
    for (const auto& packet : native.value_if()->values())
    {
        EXPECT_FALSE(packet.kind == input::event_kind::control_changed &&
                     packet.control == VK_RETURN);
    }
}

/// @brief A runtime field emits visible atlas-backed text and a clipped caret on focus.
TEST_F(game_input_presentation, TextBoxProducesResidentGlyphsAndCaret)
{
    ui::element_tree tree;
    const auto target = tree.create();
    ASSERT_TRUE(tree.set_panel(target, ui::leaf_layout{}));
    ui::input_session session{tree};
    ASSERT_TRUE(session.bind(target, std::make_shared<button>()));
    ASSERT_TRUE(session.configure_text_box(target, {.value = "Entry"}));
    ui::layout_engine layout{workers.dispatcher()};
    const ui::layout_rect bounds{0, 0, 160, 40};
    const auto geometry = layout.update(tree, bounds);
    ASSERT_TRUE(session.begin_frame(1, tree.snapshot(), geometry));
    ASSERT_TRUE(session.focus(target));
    project_text text;
    const auto render = [&]
    {
        text.begin(1);
        text.collect(tree, session, geometry, 1, bounds, 0);
        return text.finish(bounds, {});
    };
    const auto first = render();
    ASSERT_TRUE(first);
    const auto quads = first->geometry().quads;
    ASSERT_GT(quads.size(), 1U);
    EXPECT_NE(first->images.find(quads.front().texture), nullptr);
    EXPECT_EQ(quads.back().texture, 0U);
    const auto next = render();
    ASSERT_TRUE(next);
    ASSERT_FALSE(next->geometry().quads.empty());
    EXPECT_EQ(next->geometry().quads.front().texture, quads.front().texture);
}

/// @brief The same physical action must agree across focus, deferred commands and GPU pixels.
TEST_F(game_input_presentation, KeyboardActivationMatchesScaledPixelsAndSemantics)
{
    ASSERT_NO_FATAL_FAILURE(replay_click());
    const auto state = window.poll_events();
    ASSERT_TRUE(state.error.ok());
    ASSERT_EQ(state.width, 640U);
    ASSERT_EQ(state.height, 360U);
    ASSERT_EQ(state.dpi_scale, 2.f);
    const auto native = window.take_input();
    ASSERT_TRUE(native.has_value());
    ui_input_batch bridge{nullptr};
    ASSERT_EQ(bridge.collect(native.value_if()->values(), state.dpi_scale),
              input::input_status::ok);

    ui::element_tree tree;
    const auto target = tree.create();
    ui::layout_style style;
    style.constraints.minimum = style.constraints.maximum = {40, 24};
    style.horizontal = style.vertical = ui::layout_alignment::start;
    ASSERT_TRUE(tree.set_layout(target, style));
    ui::paint_style color;
    color.fill = true;
    color.color = {1, 0, 0, 1};
    ASSERT_TRUE(tree.set_paint(target, color));
    ui::input_session session{tree};
    ASSERT_TRUE(session.bind(target, std::make_shared<button>(), {.focusable = true}));
    ASSERT_TRUE(session.configure_keyboard_activation());
    ASSERT_TRUE(session.configure_accessibility(
        target, {.role = accessibility::role::button, .name = "Apply"}));
    ui::layout_engine layout{workers.dispatcher()};
    const auto geometry =
        layout.update(tree, {0, 0, static_cast<float>(state.width) / state.dpi_scale,
                             static_cast<float>(state.height) / state.dpi_scale});
    ASSERT_TRUE(session.begin_frame(1, tree.snapshot(), geometry));
    ASSERT_TRUE(session.process(bridge.values()));
    EXPECT_EQ(session.focused(), target);
    const auto nodes = session.accessibility_nodes({.scale = state.dpi_scale});
    ASSERT_EQ(nodes.size(), 1U);
    EXPECT_TRUE(nodes.front().focused);
    EXPECT_EQ(nodes.front().name, "Apply");
    EXPECT_EQ(nodes.front().bounds, (accessibility::rectangle{0, 0, 80, 48}));
    ASSERT_TRUE(session.tick());
    ASSERT_TRUE(session.late_tick());
    ASSERT_TRUE(session.end_frame());
    EXPECT_EQ(tree.paint(target).color, color.color);
    EXPECT_EQ(tree.commands().pending(), 2U);
    const auto batch = tree.commands().seal();
    ASSERT_EQ(batch.writes().size(), 2U);
    EXPECT_EQ(batch.writes()[0].field, ui::property::paint_red);
    EXPECT_EQ(batch.writes()[1].field, ui::property::paint_green);
    ASSERT_TRUE(tree.apply(batch));

    ui::paint_engine paint{workers.dispatcher()};
    const auto packet = paint.calculate(tree.snapshot(), geometry);
    ASSERT_TRUE(packet.status());
    ASSERT_EQ(packet.quads().size(), 1U);
    EXPECT_EQ(packet.quads().front().bounds, (ui::layout_rect{0, 0, 40, 24}));
    ASSERT_TRUE(session.shutdown(2));
    check_pixels(packet, state);
}

/// @brief Synchronize the close request with the first restored presentation.
struct presentation_run
{
    presentation_feedback feedback;         ///< Read only after a matching frame acknowledgement.
    std::atomic<std::uint64_t> rendered{0}; ///< Acknowledged frame identity.
    std::binary_semaphore resume{0}; ///< Hold frame three until the main thread closes admission.
    bool drained = false;            ///< Published only at join.
    bool shutdown = false;           ///< Set after graphics validation.
};

/// @brief Drive the real game graphics owner while controlling only the timing of return.
class observed_graphics final : public game_frames::handler
{
  public:
    observed_graphics(jobs::job_system& workers, const window::presentation_target& lease,
                      presentation_run& run)
        : run_{run}, graphics_{workers, lease,
                               true,    std::make_shared<std::pmr::synchronized_pool_resource>(),
                               {},      run.feedback,
                               false}
    {
    } ///< Use WARP and require geometry without external image data.

    bool render(const game_frames::snapshot& frame) noexcept override
    {
        // Complete the fallback texture upload before measuring accepted content presentations.
        if (!graphics_.ready() || (frame.id == 1 && !graphics_.drain()) || !graphics_.render(frame))
        {
            return false;
        }

        run_.rendered.store(frame.id, std::memory_order_release);
        return frame.id != 3 || run_.resume.try_acquire_for(std::chrono::seconds{10});
    } ///< The owner can enqueue exactly one more snapshot before closing.

    bool drain() noexcept override
    {
        run_.drained = graphics_.drain();
        return run_.drained;
    } ///< Wait for actual GPU completion.

    bool shutdown() noexcept override
    {
        run_.shutdown = run_.drained && graphics_.shutdown();
        return run_.shutdown;
    } ///< Check the device before retiring the handler.
  private:
    presentation_run& run_;     ///< Main reads the non-atomic observations only after join.
    graphics_handler graphics_; ///< Destroyed on the coordinator thread.
};

/// @brief Join with owner-side message pumping even when a test assertion returns early.
class presentation_guard
{
  public:
    presentation_guard(window::window& window, game_frames::loop& loop, presentation_run& run)
        : window_{window}, loop_{loop}, run_{run}
    {
    } ///< Borrow through the joined lifetime.

    ~presentation_guard()
    {
        run_.resume.release();
        EXPECT_TRUE(loop_
                        .try_stop_and_join(
                            [this]() noexcept
                            {
                                pump();
                            })
                        .has_value());
    } ///< Unblock before any drain.

    bool rendered(std::uint64_t id)
    {
        while (run_.rendered.load(std::memory_order_acquire) != id)
        {
            if (loop_.finished() || std::chrono::steady_clock::now() >= deadline_)
            {
                return false;
            }

            pump();
        }

        return true;
    } ///< Wait only for a specific publication, with a shared diagnostic deadline.
  private:
    void pump() noexcept
    {
        EXPECT_TRUE(window_.poll_events().error.ok());
        EXPECT_TRUE(window_.wait_for_events(1).ok());
    } ///< Keep DXGI responsive.

    window::window& window_;  ///< Native owner.
    game_frames::loop& loop_; ///< Queue and worker.
    presentation_run& run_;   ///< Test-owned gate.
    const std::chrono::steady_clock::time_point deadline_ =
        std::chrono::steady_clock::now() + std::chrono::seconds{25}; ///< Leave room for GPU drain.
};

/// @brief Close a full queue after restoration, retaining work until the coordinator joins.
TEST_F(game_input_presentation, CloseDrainsAcceptedFramesDuringResizeAndRestore)
{
    ui::element_tree tree;
    const auto target = tree.create();
    ui::paint_style color;
    color.fill = true;
    ASSERT_TRUE(tree.set_paint(target, color));
    ui::layout_engine layout{workers.dispatcher()};
    ui::paint_engine paint{workers.dispatcher()};
    const auto geometry = layout.update(tree, {0, 0, 320, 180});
    auto packet = std::make_shared<const ui_images::frame_payload>(
        paint.calculate(tree.snapshot(), geometry), ui_images::image_frame{});
    ASSERT_EQ(packet->geometry().quads.size(), 1U);
    std::weak_ptr<const ui_images::frame_payload> retained = packet;
    presentation_run run;
    game_frames::loop loop{[this, lease = window.share_presentation(), &run]() noexcept
                           {
                               return std::make_unique<observed_graphics>(workers, lease, run);
                           },
                           {.capacity = 1}};
    {
        presentation_guard guard{window, loop, run};
        ASSERT_TRUE(loop.try_submit({1, window.poll_events(), packet}));
        ASSERT_TRUE(guard.rendered(1));
        EXPECT_EQ(run.feedback.presented.load(), 1U);

        SendMessageW(handle, WM_SIZE, SIZE_MINIMIZED, 0);
        const auto minimized = window.poll_events();
        ASSERT_TRUE(minimized.minimized);
        ASSERT_TRUE(loop.try_submit({2, minimized, packet}));
        ASSERT_TRUE(guard.rendered(2));
        EXPECT_EQ(run.feedback.presented.load(), 1U);

        ASSERT_TRUE(window.resize(480, 270).ok());
        const auto restored = window.poll_events();
        ASSERT_FALSE(restored.minimized);
        ASSERT_EQ(restored.width, 480U);
        ASSERT_EQ(restored.height, 270U);
        ASSERT_TRUE(loop.try_submit({3, restored, packet}));
        ASSERT_TRUE(guard.rendered(3));
        EXPECT_EQ(run.feedback.presented.load(), 2U);
        ASSERT_TRUE(loop.try_submit({4, restored, std::move(packet)}));
        EXPECT_EQ(loop.try_admit({5, restored}), render_host::frame_admission::full);
        SendMessageW(handle, WM_CLOSE, 0, 0);
        const auto closed = window.poll_events();
        ASSERT_TRUE(closed.close_requested);
        ASSERT_TRUE(loop.request_stop());
        EXPECT_EQ(loop.try_admit({5, closed}), render_host::frame_admission::closed);
        EXPECT_FALSE(retained.expired());
    }

    EXPECT_TRUE(loop.finished());
    EXPECT_TRUE(run.drained);
    EXPECT_TRUE(run.shutdown);
    EXPECT_TRUE(retained.expired());
    EXPECT_EQ(run.feedback.presented.load(), 2U);
    EXPECT_EQ(run.feedback.result.load(), renderer::frame_result::surface_closed);
    const auto counts = loop.statistics();
    EXPECT_EQ(counts.completed, 4U);
    EXPECT_EQ(counts.accepted, counts.completed);
    EXPECT_EQ(counts.queued, 0U);
    EXPECT_EQ(counts.failed, 0U);
    EXPECT_EQ(counts.discarded, 0U);
}
} // namespace
} // namespace atlas::application::tests
