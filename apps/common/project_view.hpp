/** @file @brief Main-thread composition of a project's typed startup UI. */
#pragma once
#include "input_adapter.hpp"
#include "project_text.hpp"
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
        if (storage.is_prepared(startup))
        {
            const auto prepared = ui_content::load_prepared(startup, context);
            if (prepared)
            {
                content_ = ui_content::build_prepared(*prepared, context);
            }
        }
        else
        {
            const auto source = ui_content::load(startup, context);
            if (source)
            {
                content_ = ui_content::instance::build(*source, context);
            }
        }
    }

    bool valid() const noexcept
    {
        return content_ && !failed_;
    } ///< Startup composition succeeded.

    /// @brief Route input and publish immutable authored geometry for the render coordinator.
    std::shared_ptr<const ui_images::frame_payload> snapshot(const window::window_state& window,
                                                             std::span<const input::event> events,
                                                             ui::accessibility_frame* semantics)
    {
        if (!valid())
        {
            return {};
        }

        const float density = window.dpi_scale;
        input_status_ = routed_.collect(events, density);
        if (input_status_ != input::input_status::ok)
        {
            return {};
        }

        const ui::layout_rect viewport{0, 0, static_cast<float>(window.width) / density,
                                       static_cast<float>(window.height) / density};
        auto& tree = content_->tree();
        auto& input = content_->input();
        auto geometry = layout_.update(tree, viewport);
        if (geometry.status() && content_->measure_generated(geometry))
        {
            geometry = layout_.update(tree, viewport);
        }

        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = now - tick_;
        tick_ = now;
        ++frame_;
        if (!geometry.status() ||
            !content_->advance_animation(
                std::chrono::duration_cast<ui_content::animation_time>(elapsed)) ||
            !content_->begin_models(frame_) ||
            !input.begin_frame(frame_, tree.snapshot(), geometry,
                               std::chrono::duration<float>(elapsed).count()))
        {
            failed_ = true;
            return {};
        }

        content_->restore_generated_focus();
        if (!content_->synchronize() || !input.process(routed_.values()) ||
            (semantics && (!semantics->route(input) || !semantics->capture(input))) ||
            !input.tick() || !input.late_tick() || !input.end_frame() ||
            !content_->dispatch_animation_events() || !content_->synchronize() ||
            !content_->publish_animation() || !tree.apply(tree.commands().seal()) ||
            !content_->synchronize_generated())
        {
            failed_ = true;
            return {};
        }

        geometry = layout_.update(tree, viewport);
        if (!geometry.status())
        {
            failed_ = true;
            return {};
        }

        auto paint = paint_.calculate(tree.snapshot(), geometry);
        if (!paint.status())
        {
            failed_ = true;
            return {};
        }

        text_.begin(density);
        text_.collect(tree, input, geometry, 1, viewport, paint.quads().size());
        return text_.finish(viewport, {paint.quads().begin(), paint.quads().end()});
    }

    /// @brief Deliver final input lifecycle before releasing the mounted sources.
    bool shutdown()
    {
        if (!content_)
        {
            return true;
        }

        auto& tree = content_->tree();
        (void)tree.commands().discard_pending();
        const bool ready = content_->begin_models(++frame_);
        return content_->input().shutdown(frame_) && ready && tree.apply(tree.commands().seal());
    }

    /// @brief Distinguish rejected input from a pending presentation.
    [[nodiscard]] input::input_status input_failure() const noexcept
    {
        return input_status_;
    }

  private:
    project_text text_; ///< Runtime text atlas and layer placements.
    input::input_status input_status_{input::input_status::ok}; ///< Latest physical batch outcome.
    bool failed_ = false;      ///< A failed UI frame must never publish its partial result.
    ui::layout_engine layout_; ///< Calculate viewport geometry on the coordinator.
    ui::paint_engine paint_;   ///< Create immutable render packets.
    ui_input_batch routed_;    ///< Reusable input adapter buffer.
    std::unique_ptr<ui_content::instance> content_; ///< Authored tree and its script domain.
    std::chrono::steady_clock::time_point tick_ = std::chrono::steady_clock::now(); ///< Last tick.
    std::uint64_t frame_ = 1; ///< Construction owns frame one; presentation starts at two.
};
} // namespace atlas::application
