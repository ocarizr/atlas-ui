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
    atlas::renderer::resource_store resources; ///< Coordinator-owned GPU data.
    atlas::renderer::pass_renderer renderer;   ///< Configured large frame admission.
    atlas::renderer::texture_handle target;    ///< One small offscreen output.
    atlas::renderer::buffer_handle geometry;   ///< Repeated immutable primitive.
    atlas::renderer::pipeline_handle pipeline; ///< Repeated immutable pipeline.

    /// @brief Allocate reusable geometry once outside measured submissions.
    explicit workload(atlas::renderer::device& device)
        : resources(device), renderer(resources, {4, 16, 65536, 2, 8})
    {
        using namespace atlas::renderer;
        target = resources.create_texture({4, 4, texture_role::color_target});
        const std::array<vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {}},
                                              {{-1, 3, 0}, {1, 1, 1, 1}, {}},
                                              {{3, -1, 0}, {1, 1, 1, 1}, {}}}};
        geometry = resources.create_buffer({sizeof(vertices)});
        resources.wait(resources.upload(geometry, std::as_bytes(std::span{vertices})));
        pipeline = renderer.create_pipeline({});
    }

    /// @brief Build immutable input outside the measured interval.
    atlas::renderer::frame_plan frame(workload_size size) const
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

        return frame_plan{descriptions};
    }
};

} // namespace atlas::renderer_jobs::benchmarks
