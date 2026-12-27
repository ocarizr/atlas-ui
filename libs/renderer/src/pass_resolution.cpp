/** @file @brief Whole-frame validation and prospective resource-state simulation. */
#include "pass_renderer_state.hpp"
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::renderer
{
namespace
{
using draw_result = result<detail::resolved_draw, frame_errc>; ///< Resolved packet or rejection.
using resolution_result =
    result<std::vector<detail::resolved_pass>, frame_errc>; ///< Pinned commands.

/// @brief Check finite floating-point arrays before crossing the native boundary.
template <std::size_t Size> bool finite(const std::array<float, Size>& values) noexcept
{
    return std::all_of(values.begin(), values.end(),
                       [](float value)
                       {
                           return std::isfinite(value);
                       });
}

/// @brief Validate explicit load/store enum values and initialization.
frame_validation_result attachment(load_action load, store_action store, bool initialized) noexcept
{
    if ((load != load_action::clear && load != load_action::load) ||
        (store != store_action::store && store != store_action::discard))
    {
        return frame_validation_result::failure(frame_errc::invalid_action);
    }

    if (load == load_action::load && !initialized)
    {
        return frame_validation_result::failure(frame_errc::uninitialized_load);
    }

    return frame_validation_result::success();
}

/// @brief Reject nonfinite and out-of-range clear colors.
frame_validation_result clear_color(const std::array<float, 4>& color) noexcept
{
    if (!finite(color) || std::any_of(color.begin(), color.end(),
                                      [](float value)
                                      {
                                          return value < 0 || value > 1;
                                      }))
    {
        return frame_validation_result::failure(frame_errc::invalid_color);
    }

    return frame_validation_result::success();
}

/// @brief Validate optional draw rectangles against attachment bounds.
frame_validation_result rectangles(const draw_packet& draw, texture_description extent) noexcept
{
    if (!finite(draw.transform) || !finite(draw.tint) || !finite(draw.pixel_parameters))
    {
        return frame_validation_result::failure(frame_errc::invalid_constants);
    }

    if (draw.scissor)
    {
        const auto& rectangle = *draw.scissor;
        if (rectangle.left > rectangle.right || rectangle.top > rectangle.bottom ||
            rectangle.right > extent.width || rectangle.bottom > extent.height)
        {
            return frame_validation_result::failure(frame_errc::invalid_scissor);
        }
    }

    if (draw.viewport)
    {
        const auto& viewport = *draw.viewport;
        if (!finite(std::array{viewport.x, viewport.y, viewport.width, viewport.height}) ||
            viewport.x < 0 || viewport.y < 0 || viewport.width <= 0 || viewport.height <= 0 ||
            viewport.x + viewport.width > static_cast<float>(extent.width) ||
            viewport.y + viewport.height > static_cast<float>(extent.height))
        {
            return frame_validation_result::failure(frame_errc::invalid_viewport);
        }
    }

    return frame_validation_result::success();
}
} // namespace

/// @brief Validate prospective input states and bind a reference to the pinned immutable packet.
draw_result pass_renderer::impl::resolve_draw(const draw_packet& draw,
                                              const detail::resolved_pass& pass,
                                              std::vector<scheduled_resource>& states,
                                              std::vector<std::uint32_t>& descriptors)
{
    const auto* pipeline = live_slot(pipelines, identity, draw.pipeline);
    if (!pipeline)
    {
        return draw_result::failure(frame_errc::invalid_handle);
    }

    if ((pipeline->depth != depth_mode::disabled) != pass.depth.has_value())
    {
        return draw_result::failure(frame_errc::incompatible_depth);
    }

    if (pipeline->color_format != pass.extent.resolved_format())
    {
        return draw_result::failure(frame_errc::incompatible_format);
    }

    const auto* vertices = live_slot(resources->entries, resources->identity, draw.vertices);
    if (!vertices)
    {
        return draw_result::failure(frame_errc::invalid_handle);
    }

    auto& vertex_state = states[draw.vertices.index];
    const auto available = vertices->payload / sizeof(vertex);
    if (!vertex_state.initialized || vertices->payload % sizeof(vertex) != 0 ||
        draw.vertex_count == 0 || draw.vertex_count % 3 != 0 || draw.first_vertex > available ||
        draw.vertex_count > available - draw.first_vertex ||
        vertices->payload > std::numeric_limits<std::uint32_t>::max())
    {
        return draw_result::failure(frame_errc::invalid_vertices);
    }

    if (const auto check = rectangles(draw, pass.extent); !check.has_value())
    {
        return draw_result::failure(*check.error_if());
    }

    detail::resolved_draw command{
        draw, pipeline->allocation, {vertices->allocation, vertex_state.state}, {}};
    vertex_state.state = resource_state::shader_read;
    vertex_state.touched = true;
    if (pipeline->allocation->textured)
    {
        const auto* descriptor =
            live_slot(resources->descriptors, resources->identity, draw.texture);
        if (!descriptor)
        {
            return draw_result::failure(frame_errc::invalid_handle);
        }

        auto& texture = resources->entries[descriptor->resource];
        if (pipeline->coverage && texture.description.resolved_format() != texture_format::r8_unorm)
        {
            return draw_result::failure(frame_errc::invalid_coverage);
        }

        auto& texture_state = states[descriptor->resource];
        if (descriptor->resource == pass.description.color.target.index)
        {
            return draw_result::failure(frame_errc::feedback);
        }

        if (!texture_state.initialized)
        {
            return draw_result::failure(frame_errc::uninitialized_texture);
        }

        command.texture = detail::pass_resource{texture.allocation, texture_state.state};
        texture_state.state = resource_state::shader_read;
        texture_state.touched = true;
        descriptors.push_back(draw.texture.index);
    }
    else if (draw.texture.owner != 0)
    {
        return draw_result::failure(frame_errc::unexpected_texture);
    }

    return draw_result::success(std::move(command));
}

/// @brief Track prospective attachment contents through one pass and its draws.
result<detail::resolved_pass, frame_errc>
pass_renderer::impl::resolve_pass(const pass_description& pass,
                                  std::vector<scheduled_resource>& states,
                                  std::vector<std::uint32_t>& descriptors)
{
    using pass_result =
        result<detail::resolved_pass, frame_errc>; ///< One pass or its first failure.
    const auto* color = live_slot(resources->entries, resources->identity, pass.color.target);
    if (!color)
    {
        return pass_result::failure(frame_errc::invalid_handle);
    }

    auto& color_state = states[pass.color.target.index];
    if (color->description.role != texture_role::color_target)
    {
        return pass_result::failure(frame_errc::invalid_target);
    }

    if (const auto check = attachment(pass.color.load, pass.color.store, color_state.initialized);
        !check.has_value())
    {
        return pass_result::failure(*check.error_if());
    }

    if (const auto check = clear_color(pass.color.clear_color); !check.has_value())
    {
        return pass_result::failure(*check.error_if());
    }

    detail::resolved_pass resolved{
        pass, color->description, {color->allocation, color_state.state}, {}, {}};
    color_state.state = resource_state::render_target;
    color_state.touched = true;
    color_state.written = true;
    if (pass.depth)
    {
        const auto* depth = live_slot(resources->entries, resources->identity, pass.depth->target);
        if (!depth)
        {
            return pass_result::failure(frame_errc::invalid_handle);
        }

        auto& depth_state = states[pass.depth->target.index];
        if (depth->description.role != texture_role::depth_target ||
            depth->description.width != color->description.width ||
            depth->description.height != color->description.height)
        {
            return pass_result::failure(frame_errc::invalid_depth);
        }

        if (const auto check =
                attachment(pass.depth->load, pass.depth->store, depth_state.initialized);
            !check.has_value())
        {
            return pass_result::failure(*check.error_if());
        }

        if (!std::isfinite(pass.depth->clear_depth) || pass.depth->clear_depth < 0 ||
            pass.depth->clear_depth > 1)
        {
            return pass_result::failure(frame_errc::invalid_clear_depth);
        }

        resolved.depth = detail::pass_resource{depth->allocation, depth_state.state};
        depth_state.state = resource_state::depth_write;
        depth_state.touched = true;
        depth_state.written = true;
        depth_state.initialized = pass.depth->store == store_action::store;
    }

    resolved.draws.reserve(pass.draws.size());
    for (const auto& draw : pass.draws)
    {
        auto packet = resolve_draw(draw, resolved, states, descriptors);
        if (const auto* error = packet.error_if())
        {
            return pass_result::failure(*error);
        }

        resolved.draws.push_back(std::move(*packet.value_if()));
    }

    color_state.initialized = pass.color.store == store_action::store;
    return pass_result::success(std::move(resolved));
}

/// @brief Fully validate ordered resource states and borrow frame parameters without GPU side
/// effects.
resolution_result pass_renderer::impl::resolve(const frame_plan& frame,
                                               std::vector<scheduled_resource>& states,
                                               std::vector<std::uint32_t>& descriptors)
{
    diagnostics::operation_measurement scope{resources->destinations,
                                             {"pass.validate", "renderer.cpu"}};
    if (frame.passes().size() > limits.max_passes)
    {
        scope.fail();
        return resolution_result::failure(frame_errc::pass_limit);
    }

    states.reserve(resources->entries.size());
    for (const auto& entry : resources->entries)
    {
        states.push_back({entry.state, entry.initialized});
    }

    std::vector<detail::resolved_pass> result;
    result.reserve(frame.passes().size());
    std::size_t draws = 0;
    for (const auto& pass : frame.passes())
    {
        if (pass.draws.size() > limits.max_draws - draws)
        {
            scope.fail();
            return resolution_result::failure(frame_errc::draw_limit);
        }

        draws += pass.draws.size();
        auto resolved = resolve_pass(pass, states, descriptors);
        if (const auto* error = resolved.error_if())
        {
            scope.fail();
            return resolution_result::failure(*error);
        }

        result.push_back(std::move(*resolved.value_if()));
    }

    return resolution_result::success(std::move(result));
}

/// @brief Run the submission validation on scratch state without recording or committing it.
frame_validation_result pass_renderer::validate_frame(const frame_plan& frame) const
{
    const auto access = try_access();
    if (const auto* error = access.error_if())
    {
        return frame_validation_result::failure(*error == resource_errc::wrong_thread
                                                    ? frame_errc::wrong_thread
                                                    : frame_errc::recording);
    }

    std::vector<scheduled_resource> states;
    std::vector<std::uint32_t> descriptors;
    // Diagnostic callbacks may replace the caller's frame during resolution.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
    const auto snapshot = frame;
    const auto resolved = impl_->resolve(snapshot, states, descriptors);
    if (const auto* error = resolved.error_if())
    {
        return frame_validation_result::failure(*error);
    }

    return frame_validation_result::success();
}
} // namespace atlas::renderer
