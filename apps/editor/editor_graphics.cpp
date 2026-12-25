/** @file @brief Present editor chrome and preview without crossing mutable thread ownership. */
#include "editor_graphics.hpp"
#include "drag_feedback.hpp"
#include "panels.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/renderer_content/images.hpp>

namespace atlas::editor
{
namespace
{
/// @brief Keep renderer adapter selection independent from window and document policy.
renderer::device_options graphics_options(bool software)
{
    renderer::device_options options;
    if (software)
    {
        options.adapter = renderer::adapter_preference::software;
    }

    return options;
}
} // namespace

/// @brief Compose only the resources used by the editor viewport.
editor_graphics::editor_graphics(const window::presentation_target& target, jobs::job_system& jobs,
                                 bool software, const diagnostics::services& sinks,
                                 std::atomic<std::uint64_t>& presented)
    : sinks_{sinks}, device_{graphics_options(software), {}, sinks}, surface_{device_, target},
      resources_{device_}, passes_{resources_}, recording_{jobs.dispatcher()}, presented_{presented}
{
}

/// @brief Preserve the previous presentation while a bounded candidate atlas uploads.
bool editor_graphics::update_atlas(std::shared_ptr<const editor_frame> incoming)
{
    if (!incoming->atlas)
    {
        return false;
    }

    if (pending_atlas_)
    {
        const auto state = pending_atlas_->ready();
        if (!state.has_value())
        {
            return false;
        }

        if (*state.value_if())
        {
            active_atlas_ = std::move(pending_atlas_);
            active_ = std::move(pending_);
        }
    }

    if (!pending_atlas_ && active_ && active_->atlas == incoming->atlas)
    {
        active_ = incoming;
    }

    if (!pending_atlas_ && (!active_ || active_->atlas != incoming->atlas))
    {
        auto upload = ui_text::uploaded_atlas::create(resources_, *incoming->atlas, 1, sinks_);
        if (!upload.has_value())
        {
            return false;
        }

        pending_atlas_ = std::move(*upload.value_if());
        pending_ = std::move(incoming);
    }

    return true;
}

/// @brief Fence-protect the previous target during a viewport resize.
bool editor_graphics::prepare_target(renderer::surface_extent extent)
{
    if (target_.owner != 0 && extent_.width == extent.width && extent_.height == extent.height)
    {
        return true;
    }

    if (target_.owner != 0)
    {
        if (!resources_.try_release(target_).has_value())
        {
            return false;
        }

        target_ = {};
    }

    const auto texture = resources_.try_create_texture(
        {extent.width, extent.height, renderer::texture_role::color_target});
    if (!texture.has_value())
    {
        return false;
    }

    target_ = *texture.value_if();
    extent_ = extent;
    return true;
}

/// @brief Reuse the texture for previously uploaded immutable pixels.
bool editor_graphics::bind_image(std::uint64_t key,
                                 std::shared_ptr<const renderer_content::image_data> image)
{
    auto found = material_textures_.find(key);
    if (found != material_textures_.end() && found->second.pixels != image)
    {
        if (!resources_.try_release(found->second.view).has_value() ||
            !resources_.try_release(found->second.texture).has_value())
        {
            return false;
        }

        material_textures_.erase(found);
        found = material_textures_.end();
    }

    if (found == material_textures_.end())
    {
        const auto texture = resources_.try_create_texture({image->width, image->height,
                                                            renderer::texture_role::sampled,
                                                            renderer::texture_format::rgba8_srgb});
        if (!texture.has_value())
        {
            return false;
        }

        const auto handle = *texture.value_if();
        const auto upload = resources_.try_upload(handle, image->pixels);
        if (!upload.has_value() || !resources_.try_wait(*upload.value_if()).has_value())
        {
            (void)resources_.try_release(handle);
            return false;
        }

        const auto view = resources_.try_create_view(handle);
        if (!view.has_value())
        {
            (void)resources_.try_release(handle);
            return false;
        }

        found = material_textures_
                    .emplace(key, resident_image{handle, *view.value_if(), std::move(image)})
                    .first;
    }

    bindings_.push_back({key, found->second.view});
    return true;
}

/// @brief Merge sampled material views with glyph bindings on the graphics owner.
bool editor_graphics::update_material_textures()
{
    const auto atlas_bindings = active_atlas_->bindings();
    if (!atlas_bindings.has_value())
    {
        return false;
    }

    bindings_.assign(atlas_bindings.value_if()->begin(), atlas_bindings.value_if()->end());
    for (auto it = material_textures_.begin(); it != material_textures_.end();)
    {
        const bool retained =
            it->first == material_preview_texture_key
                ? bool(active_->inspector_pixels)
                : active_->document_pixels.find(it->first & ~document_image_key_bit) != nullptr;
        if (retained)
        {
            ++it;
            continue;
        }

        if (!resources_.try_release(it->second.view).has_value() ||
            !resources_.try_release(it->second.texture).has_value())
        {
            return false;
        }

        it = material_textures_.erase(it);
    }

    if (active_->inspector_pixels &&
        !bind_image(material_preview_texture_key, active_->inspector_pixels))
    {
        return false;
    }

    for (const auto& image : active_->document_pixels.entries())
    {
        if (image.pixels && !bind_image(image.key | document_image_key_bit, image.pixels))
        {
            return false;
        }
    }

    return true;
}

/// @brief Consume a CPU packet and submit its full UI with painter order intact.
bool editor_graphics::render(const editor_frames::snapshot& frame)
{
    diagnostics::operation_measurement scope{sinks_, {"editor.present", "editor"}};
    const renderer::surface_extent extent{frame.window.width, frame.window.height};
    const auto& packet = frame.content;
    if (!packet || frame.window.minimized || frame.window.close_requested || extent.width == 0 ||
        extent.height == 0)
    {
        return true;
    }

    if (!painter_)
    {
        auto created = ui_renderer::paint_renderer::create(resources_, passes_, {}, sinks_);
        if (!created.has_value())
        {
            scope.fail();
            return false;
        }

        painter_ = std::move(*created.value_if());
    }

    if (!surface_.try_resize(extent).has_value())
    {
        scope.fail();
        return false;
    }

    auto& fence = fences_[frame.id % fences_.size()];
    const auto base = packet->base ? packet->base : packet;
    if (!resources_.try_wait(fence).has_value() || !resources_.try_collect().has_value() ||
        !update_atlas(base))
    {
        scope.fail();
        return false;
    }

    if (!active_)
    {
        return true;
    }

    if (!prepare_target(extent))
    {
        scope.fail();
        return false;
    }

    std::span<const ui::paint_quad> quads = active_->quads;
    if (packet->drag && active_ == base)
    {
        drag_quads_.assign(quads.begin(), quads.end());
        drag_quads_.push_back(drag_marker(*packet->drag, active_->viewport));
        drag_quads_.insert(drag_quads_.end(), packet->quads.begin(), packet->quads.end());
        quads = drag_quads_;
    }

    if (!update_material_textures())
    {
        scope.fail();
        return false;
    }

    const auto submitted =
        painter_->submit_quads({active_->viewport, quads}, target_, extent, bindings_, &recording_);
    if (!submitted.has_value())
    {
        scope.fail();
        return false;
    }

    fence = *submitted.value_if();
    const auto shown = surface_.try_present(resources_, target_);
    if (!shown.has_value())
    {
        scope.fail();
        return false;
    }

    if (*shown.value_if() == renderer::frame_result::presented)
    {
        presented_.fetch_add(1, std::memory_order_relaxed);
    }

    return true;
}

/// @brief Drain the device before surface destruction.
bool editor_graphics::drain()
{
    return device_.try_wait_idle().has_value();
}

/// @brief Report native diagnostics even after a failed drain.
bool editor_graphics::shutdown()
{
    const auto errors = device_.try_debug_error_count();
    return errors.has_value() && *errors.value_if() == 0;
}
} // namespace atlas::editor
