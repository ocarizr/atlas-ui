/** @file @brief Owner-thread presentation of a packaged Flow Manager graph. */
#pragma once
#include "input_adapter.hpp"
#include <atlas/ui_content/flow_viewport.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <atlas/ui_images/image_renderer.hpp>
#include <atlas/window/window.hpp>
#include <chrono>

namespace atlas::application
{
/// @brief Keep the manager, viewport and owner-frame inputs alive across presentation.
class project_flow_view
{
  public:
    /// @brief Construct the viewport and schedule the graph's initial presentation.
    project_flow_view(assets::asset_ref root, const ui_content::construction& context,
                      const jobs::job_dispatcher& dispatcher)
        : flow_(ui_content::build_prepared_flow(ui_content::load_prepared_flow(root, context),
                                                context)),
          layout_(dispatcher, {}, context.memory, context.diagnostics),
          paint_(dispatcher, {}, context.memory, context.diagnostics),
          viewport_(*flow_, layout_, paint_, context.diagnostics), input_(context.memory.get())
    {
        flow_->start();
    }

    /// @brief Suppress presentation until the Flow Manager publishes its initial screens.
    std::shared_ptr<const ui_images::frame_payload> snapshot(const window::window_state& state,
                                                             std::span<const input::event> events,
                                                             ui::accessibility_frame* accessibility)
    {
        const auto status = flow_->advance(++frame_);
        if (status == ui_content::flow_status::failed && !ready_)
        {
            std::rethrow_exception(flow_->failure());
        }

        if (status == ui_content::flow_status::rejected && !ready_)
        {
            throw std::runtime_error("Flow Manager rejected the initial presentation");
        }

        ready_ |= status == ui_content::flow_status::committed;
        if (!ready_)
        {
            return {};
        }

        input_.clear();
        const float density = state.dpi_scale;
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

            input_.on_input(event);
        }

        const auto now = std::chrono::steady_clock::now();
        const auto seconds = std::chrono::duration<float>(now - tick_).count();
        tick_ = now;
        const ui::layout_rect bounds{0, 0, static_cast<float>(state.width) / density,
                                     static_cast<float>(state.height) / density};
        return std::make_shared<const ui_images::frame_payload>(
            bounds, viewport_.frame(frame_, bounds, input_.values(),
                                    {.delta_seconds = seconds, .accessibility = accessibility}));
    }

    void shutdown()
    {
        flow_->shutdown(++frame_);
    } ///< Retire input before releasing the mount.

  private:
    std::unique_ptr<ui_content::flow_manager> flow_; ///< Own active and pending compositions.
    ui::layout_engine layout_;                       ///< Shared layout policy.
    ui::paint_engine paint_;                         ///< Shared paint policy.
    ui_content::flow_viewport viewport_; ///< Route input and compose all visible regions.
    ui_input_batch input_;               ///< Translate native input on the owner.
    std::uint64_t frame_ = 1;            ///< Monotonic UI frame.
    bool ready_ = false;                 ///< Initial composition committed.
    std::chrono::steady_clock::time_point tick_ = std::chrono::steady_clock::now(); ///< Last frame.
};
} // namespace atlas::application
