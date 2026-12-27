/** @file @brief Shared immutable recording plans and reusable native resources. */
#pragma once
#include <atlas/renderer/passes.hpp>

namespace atlas::renderer_jobs::benchmarks
{
/// @brief Named workload dimensions avoid interchangeable count parameters.
struct workload_size
{
    std::size_t draws;  ///< Total draws in a frame.
    std::size_t passes; ///< Number of ordered passes.
};

/// @brief Small GPU footprint isolates CPU recording without claiming GPU performance.
struct workload
{
    std::unique_ptr<atlas::renderer::resource_store> resources; ///< Coordinator-owned GPU data.
    std::unique_ptr<atlas::renderer::pass_renderer> renderer; ///< Configured large frame admission.
    atlas::renderer::texture_handle target;                   ///< One small offscreen output.
    atlas::renderer::buffer_handle geometry;                  ///< Repeated immutable primitive.
    atlas::renderer::pipeline_handle pipeline;                ///< Repeated immutable pipeline.

    /// @brief Allocate reusable geometry once outside measured submissions.
    bool initialize(atlas::renderer::device& device,
                    atlas::renderer::pass_limits limits = {4, 16, 65536, 2, 8})
    {
        using namespace atlas::renderer;
        auto registry = resource_store::try_create(device);
        if (!registry.has_value())
        {
            return false;
        }

        resources = std::move(*registry.value_if());
        auto passes = pass_renderer::try_create(*resources, limits);
        if (!passes.has_value())
        {
            return false;
        }

        renderer = std::move(*passes.value_if());
        const auto texture = resources->try_create_texture({4, 4, texture_role::color_target});
        if (!texture.has_value())
        {
            return false;
        }

        target = *texture.value_if();
        const std::array<vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {}},
                                              {{-1, 3, 0}, {1, 1, 1, 1}, {}},
                                              {{3, -1, 0}, {1, 1, 1, 1}, {}}}};
        const auto buffer = resources->try_create_buffer({sizeof(vertices)});
        if (!buffer.has_value())
        {
            return false;
        }

        geometry = *buffer.value_if();
        const auto uploaded = resources->try_upload(geometry, std::as_bytes(std::span{vertices}));
        if (!uploaded.has_value() || !resources->try_wait(*uploaded.value_if()).has_value())
        {
            return false;
        }

        const auto created = renderer->try_create_pipeline({});
        if (!created.has_value())
        {
            return false;
        }

        pipeline = *created.value_if();
        return true;
    }

    /// @brief Build immutable input outside the measured interval.
    atlas::renderer::resource_result<atlas::renderer::frame_plan> frame(workload_size size) const
    {
        using namespace atlas::renderer;
        auto descriptions = std::vector<pass_description>(size.passes);
        for (std::size_t index = 0; index < size.passes; ++index)
        {
            auto& pass = descriptions[index];
            pass.color.target = target;
            pass.color.load = index == 0 ? load_action::clear : load_action::load;
            for (std::size_t draw = index; draw < size.draws; draw += size.passes)
            {
                draw_packet packet;
                packet.pipeline = pipeline;
                packet.vertices = geometry;
                packet.vertex_count = 3;
                pass.draws.push_back(packet);
            }
        }

        return frame_plan::try_create(descriptions);
    }
};

} // namespace atlas::renderer_jobs::benchmarks
