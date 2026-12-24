/** @file @brief Present editor chrome and preview without crossing mutable thread ownership. */
#include "editor_graphics.hpp"
#include "drag_feedback.hpp"
#include "panels.hpp"
#include <atlas/diagnostics/instrumentation.hpp>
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
      resources_{device_}, passes_{resources_}, recording_{jobs.dispatcher()},
      painter_{resources_, passes_, {}, sinks}, presented_{presented}
{
}

/// @brief Preserve the previous presentation while a bounded candidate atlas uploads.
void editor_graphics::update_atlas(std::shared_ptr<const editor_frame> incoming)
{
    if (pending_atlas_ && pending_atlas_->ready())
    {
        active_atlas_ = std::move(pending_atlas_);
        active_ = std::move(pending_);
    }

    if (!pending_atlas_ && active_ && active_->atlas == incoming->atlas)
    {
        active_ = incoming;
    }

    if (!pending_atlas_ && (!active_ || active_->atlas != incoming->atlas))
    {
        pending_atlas_ =
            std::make_unique<ui_text::uploaded_atlas>(resources_, *incoming->atlas, 1, sinks_);
        pending_ = std::move(incoming);
    }
}

/// @brief Fence-protect the previous target during a viewport resize.
void editor_graphics::prepare_target(renderer::surface_extent extent)
{
    if (target_.owner != 0 && extent_.width == extent.width && extent_.height == extent.height)
    {
        return;
    }

    if (target_.owner != 0)
    {
        resources_.release(target_);
    }

    target_ = resources_.create_texture(
        {extent.width, extent.height, renderer::texture_role::color_target});
    extent_ = extent;
}

/// @brief Reuse the texture for previously uploaded immutable pixels.
void editor_graphics::bind_image(std::uint64_t key,
                                 std::shared_ptr<const renderer_content::image_data> image)
{
    auto found = material_textures_.find(key);
    if (found != material_textures_.end() && found->second.pixels != image)
    {
        resources_.release(found->second.view);
        resources_.release(found->second.texture);
        material_textures_.erase(found);
        found = material_textures_.end();
    }

    if (found == material_textures_.end())
    {
        const auto texture =
            resources_.create_texture({image->width, image->height, renderer::texture_role::sampled,
                                       renderer::texture_format::rgba8_srgb});
        renderer::descriptor_handle view{};
        try
        {
            resources_.wait(resources_.upload(texture, image->pixels));
            view = resources_.create_view(texture);
            found = material_textures_.emplace(key, resident_image{texture, view, std::move(image)})
                        .first;
        }
        catch (...)
        {
            if (view.owner)
            {
                resources_.release(view);
            }

            resources_.release(texture);
            throw;
        }
    }

    bindings_.push_back({key, found->second.view});
}

/// @brief Merge sampled material views with glyph bindings on the graphics owner.
void editor_graphics::update_material_textures()
{
    const auto atlas_bindings = active_atlas_->bindings();
    bindings_.assign(atlas_bindings.begin(), atlas_bindings.end());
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

        resources_.release(it->second.view);
        resources_.release(it->second.texture);
        it = material_textures_.erase(it);
    }

    if (active_->inspector_pixels)
    {
        bind_image(material_preview_texture_key, active_->inspector_pixels);
    }

    for (const auto& image : active_->document_pixels.entries())
    {
        if (image.pixels)
        {
            bind_image(image.key | document_image_key_bit, image.pixels);
        }
    }
}

/// @brief Consume a CPU packet and submit its full UI with painter order intact.
void editor_graphics::render(const editor_frames::snapshot& frame)
{
    const diagnostics::operation_scope scope{sinks_, {"editor.present", "editor"}};
    const renderer::surface_extent extent{frame.window.width, frame.window.height};
    const auto& packet = frame.content;
    if (!packet || frame.window.minimized || frame.window.close_requested || extent.width == 0 ||
        extent.height == 0)
    {
        return;
    }

    surface_.resize(extent);
    auto& fence = fences_[frame.id % fences_.size()];
    resources_.wait(fence);
    resources_.collect();
    const auto base = packet->base ? packet->base : packet;
    update_atlas(base);
    if (!active_)
    {
        return;
    }

    prepare_target(extent);
    std::span<const ui::paint_quad> quads = active_->quads;
    if (packet->drag && active_ == base)
    {
        drag_quads_.assign(quads.begin(), quads.end());
        drag_quads_.push_back(drag_marker(*packet->drag, active_->viewport));
        drag_quads_.insert(drag_quads_.end(), packet->quads.begin(), packet->quads.end());
        quads = drag_quads_;
    }

    update_material_textures();
    fence =
        painter_.submit_quads({active_->viewport, quads}, target_, extent, bindings_, &recording_);
    if (surface_.present(resources_, target_) == renderer::frame_result::presented)
    {
        presented_.fetch_add(1, std::memory_order_relaxed);
    }
}

/// @brief Drain the device before surface destruction.
void editor_graphics::drain()
{
    device_.wait_idle();
}

/// @brief Report native diagnostics even after a failed drain.
void editor_graphics::shutdown()
{
    if (device_.debug_error_count() != 0)
    {
        throw std::runtime_error("Native graphics validation reported editor errors");
    }
}
} // namespace atlas::editor
