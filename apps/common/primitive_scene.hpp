/** @file @brief Render-thread UI consumer with bounded streamed-image residency. */
#pragma once
#include <atlas/diagnostics/services.hpp>
#include <atlas/ui_images/image_renderer.hpp>

namespace atlas::application
{
class primitive_scene
{
  public:
    primitive_scene(renderer::device& graphics, renderer::recording_executor& executor,
                    std::shared_ptr<std::pmr::memory_resource> memory,
                    diagnostics::services destinations = {})
        : resources_(graphics), passes_(resources_), executor_(executor),
          images_(resources_, passes_, {}, std::move(memory), destinations),
          destinations_(std::move(destinations))
    {
    } ///< Create only graphics state; main owns acquisition and immutable image metadata.

    bool ready() const noexcept
    {
        return resources_.initialization().has_value() && passes_.try_access().has_value() &&
               images_.valid();
    } ///< Require a usable resource registry, pass coordinator and image renderer.

    /// @brief Required UI content has reached presentation.
    bool content_presented() const noexcept
    {
        return content_presented_;
    }

    ///< A real decoded asset, rather than its placeholder, reached presentation.
    /// @brief Reclaim completed GPU resources without blocking.
    bool collect()
    {
        return images_.collect() && passes_.try_collect().has_value() &&
               resources_.try_collect().has_value();
    }

    ///< Reclaim only completed resources on the render coordinator.
    std::optional<renderer::frame_result>
    render(renderer::presentation_surface& surface, renderer::surface_extent extent,
           std::uint64_t frame, const ui_images::frame_payload* packet, bool require_image)
    {
        diagnostics::operation_measurement scope{destinations_,
                                                 {"application.ui.render", "application"}};
        const auto slot = frame % in_flight_.size();
        if ((in_flight_[slot].value != 0 && !resources_.try_wait(in_flight_[slot]).has_value()) ||
            !collect() || !prepare_output(extent))
        {
            scope.fail();
            return std::nullopt;
        }

        bool asset_drawn = false;
        if (packet && images_.ready())
        {
            const auto submitted = images_.submit(*packet, output_, extent, &executor_);
            if (!submitted.has_value())
            {
                scope.fail();
                return std::nullopt;
            }

            in_flight_[slot] = *submitted.value_if();
            asset_drawn = require_image ? images_.statistics().drawn_images != 0
                                        : !packet->geometry().quads.empty();
        }
        else
        {
            renderer::pass_description clear;
            clear.color.target = output_;
            clear.color.clear_color = {0.04f, 0.05f, 0.08f, 1};
            const std::array descriptions{clear};
            const auto plan = renderer::frame_plan::try_create(descriptions);
            if (!plan.has_value())
            {
                scope.fail();
                return std::nullopt;
            }

            const auto submitted = passes_.try_submit(*plan.value_if());
            if (!submitted.has_value())
            {
                scope.fail();
                return std::nullopt;
            }

            in_flight_[slot] = *submitted.value_if();
        }

        const auto presented = surface.try_present(resources_, output_);
        if (!presented.has_value())
        {
            scope.fail();
            return std::nullopt;
        }

        const auto result = *presented.value_if();
        content_presented_ =
            content_presented_ || (asset_drawn && result == renderer::frame_result::presented);
        return result;
    } ///< Pending assets remain drawable placeholders without blocking on a decode.

  private:
    /// @brief Only publish successfully allocated targets. Failed resize never retains a stale
    /// handle.
    bool prepare_output(renderer::surface_extent extent)
    {
        if (output_.owner != 0)
        {
            if (extent_.width == extent.width && extent_.height == extent.height)
            {
                return true;
            }

            if (!resources_.try_release(output_).has_value())
            {
                return false;
            }

            output_ = {};
            if (!resources_.try_collect().has_value())
            {
                return false;
            }
        }

        const auto texture = resources_.try_create_texture(
            {extent.width, extent.height, renderer::texture_role::color_target});
        if (!texture.has_value())
        {
            return false;
        }

        output_ = *texture.value_if();
        extent_ = extent;
        return true;
    }

    renderer::resource_store resources_;     ///< Native resource lifetime and aligned budgets.
    renderer::pass_renderer passes_;         ///< Generic ordered renderer.
    renderer::recording_executor& executor_; ///< Shared application job adapter.
    ui_images::image_renderer
        images_; ///< Logical residency, fallback and automatic fence tracking.
    diagnostics::services destinations_; ///< Optional logging/profiling destinations.
    renderer::texture_handle output_;    ///< Resized presentation source.
    renderer::surface_extent extent_;    ///< Current output dimensions.
    std::array<renderer::completion_token, 2> in_flight_{}; ///< Bounded CPU lead.
    bool content_presented_ = false; ///< Smoke-test success requires actual decoded image content.
}; ///< Shared technology demonstration without game-specific or authoring logic.
} // namespace atlas::application
