/** @file @brief Owner-thread presentation of a packaged Flow Manager graph. */
#pragma once
#include "input_adapter.hpp"
#include "project_text.hpp"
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
        : layout_(dispatcher, {}, context.memory, context.diagnostics),
          paint_(dispatcher, {}, context.memory, context.diagnostics), input_(context.memory.get())
    {
        const auto prepared = ui_content::load_prepared_flow(root, context);
        if (!prepared)
        {
            return;
        }

        flow_ = ui_content::build_prepared_flow(*prepared, context);
        if (!flow_)
        {
            return;
        }

        viewport_.emplace(*flow_, layout_, paint_, context.diagnostics);
        failed_ = !flow_->start();
    }

    /// @brief Suppress presentation until the Flow Manager publishes its initial screens.
    std::shared_ptr<const ui_images::frame_payload> snapshot(const window::window_state& state,
                                                             std::span<const input::event> events,
                                                             ui::accessibility_frame* accessibility)
    {
        if (!valid() || !viewport_)
        {
            return {};
        }

        const auto status = flow_->advance(++frame_);
        if (!ready_ && (status == ui_content::flow_status::failed ||
                        status == ui_content::flow_status::rejected))
        {
            failed_ = true;
            return {};
        }

        ready_ |= status == ui_content::flow_status::committed;
        if (!ready_)
        {
            return {};
        }

        const float density = state.dpi_scale;
        input_status_ = input_.collect(events, density);
        if (input_status_ != input::input_status::ok)
        {
            return {};
        }

        const auto now = std::chrono::steady_clock::now();
        const auto seconds = std::chrono::duration<float>(now - tick_).count();
        tick_ = now;
        const ui::layout_rect bounds{0, 0, static_cast<float>(state.width) / density,
                                     static_cast<float>(state.height) / density};
        text_.begin(density);
        auto quads = viewport_->frame(
            frame_, bounds, input_.values(),
            {.delta_seconds = seconds,
             .accessibility = accessibility,
             .collect_text = [this](auto& view, const auto& geometry, auto clip, float opacity,
                                    std::size_t position)
             {
                 text_.collect(view.tree(), view.input(), geometry, opacity, clip, position);
             }});
        if (!quads)
        {
            failed_ = true;
            return {};
        }

        return text_.finish(bounds, std::move(*quads));
    }

    bool shutdown()
    {
        return !flow_ || flow_->shutdown(++frame_);
    } ///< Retire input before releasing the mount.

    bool valid() const noexcept
    {
        return flow_ && !failed_;
    } ///< Initial composition remains usable.

    /// @brief Distinguish rejected input from a pending presentation.
    [[nodiscard]] input::input_status input_failure() const noexcept
    {
        return input_status_;
    }

  private:
    project_text text_; ///< Runtime text atlas and layer placements.
    input::input_status input_status_{input::input_status::ok}; ///< Latest physical batch outcome.
    std::unique_ptr<ui_content::flow_manager> flow_; ///< Own active and pending compositions.
    ui::layout_engine layout_;                       ///< Shared layout policy.
    ui::paint_engine paint_;                         ///< Shared paint policy.
    bool failed_ = false; ///< Terminal rejection before first composition.
    std::optional<ui_content::flow_viewport>
        viewport_;            ///< Route input and compose all visible regions.
    ui_input_batch input_;    ///< Translate native input on the owner.
    std::uint64_t frame_ = 1; ///< Monotonic UI frame.
    bool ready_ = false;      ///< Initial composition committed.
    std::chrono::steady_clock::time_point tick_ = std::chrono::steady_clock::now(); ///< Last frame.
};
} // namespace atlas::application
