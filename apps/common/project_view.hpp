/** @file @brief Main-thread composition of a project's typed startup UI. */
#pragma once
#include "input_adapter.hpp"
#include <atlas/ui/accessibility_frame.hpp>
#include <atlas/ui_content/instance.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <atlas/ui_images/image_renderer.hpp>
#include <atlas/window/window.hpp>
#include <chrono>

namespace atlas::application
{
/// @brief Own the live startup composition until its render loop and input have retired.
class project_view
{
  public:
    /// @brief Read the selected UI through the typed mount before opening a window.
    project_view(assets::asset_ref startup, streaming::catalog_streamer& storage,
                 const jobs::job_dispatcher& dispatcher,
                 const std::shared_ptr<std::pmr::memory_resource>& memory,
                 const diagnostics::services& sinks)
        : layout_(dispatcher, {}, memory, sinks), paint_(dispatcher, {}, memory, sinks),
          routed_(memory.get())
    {
        const ui_content::construction context{
            .storage = storage, .memory = memory, .diagnostics = sinks};
        content_ =
            storage.is_prepared(startup)
                ? ui_content::build_prepared(ui_content::load_prepared(startup, context), context)
                : ui_content::instance::build(ui_content::load(startup, context), context);
    }

    /// @brief Route input and publish immutable authored geometry for the render coordinator.
    std::shared_ptr<const render_host::frame_payload> snapshot(const window::window_state& window,
                                                               std::span<const input::event> events,
                                                               ui::accessibility_frame* semantics)
    {
        const float density = window.dpi_scale;
        const ui::layout_rect viewport{0, 0, static_cast<float>(window.width) / density,
                                       static_cast<float>(window.height) / density};
        auto& tree = content_->tree();
        auto& input = content_->input();
        auto geometry = layout_.update(tree, viewport);
        if (content_->measure_generated(geometry))
        {
            geometry = layout_.update(tree, viewport);
        }

        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = now - tick_;
        tick_ = now;
        content_->advance_animation(
            std::chrono::duration_cast<ui_content::animation_time>(elapsed));
        content_->begin_models(++frame_);
        input.begin_frame(frame_, tree.snapshot(), geometry,
                          std::chrono::duration<float>(elapsed).count());
        content_->restore_generated_focus();
        content_->synchronize();
        routed_.clear();
        for (auto event : events)
        {
            if (event.device.kind == input::device_kind::pointer)
            {
                event.position.x /= density;
                event.position.y /= density;
                if (event.kind == input::event_kind::pointer_motion)
                {
                    event.value.x /= density;
                    event.value.y /= density;
                }
            }

            routed_.on_input(event);
        }

        input.process(routed_.values());
        semantics->route(input);
        semantics->capture(input);
        input.tick();
        input.late_tick();
        input.end_frame();
        content_->dispatch_animation_events();
        content_->synchronize();
        content_->publish_animation();
        tree.apply(tree.commands().seal());
        content_->synchronize_generated();
        geometry = layout_.update(tree, viewport);
        return std::make_shared<const ui_images::frame_payload>(
            paint_.calculate(tree.snapshot(), geometry), ui_images::image_frame{});
    }

    /// @brief Deliver final input lifecycle before releasing the mounted sources.
    void shutdown()
    {
        auto& tree = content_->tree();
        tree.commands().discard_pending();
        content_->begin_models(++frame_);
        content_->input().shutdown(frame_);
        tree.apply(tree.commands().seal());
    }

  private:
    ui::layout_engine layout_; ///< Calculate viewport geometry on the coordinator.
    ui::paint_engine paint_;   ///< Create immutable render packets.
    ui_input_batch routed_;    ///< Reusable input adapter buffer.
    std::unique_ptr<ui_content::instance> content_; ///< Authored tree and its script domain.
    std::chrono::steady_clock::time_point tick_ = std::chrono::steady_clock::now(); ///< Last tick.
    std::uint64_t frame_ = 1; ///< Construction owns frame one; presentation starts at two.
};
} // namespace atlas::application
