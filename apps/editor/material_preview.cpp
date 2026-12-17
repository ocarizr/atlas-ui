/** @file @brief Ready-job decode for the material Inspector's sampled UI quad. */
#include "material_inspector.hpp"

namespace atlas::editor
{
/// @brief Decode a new sampled input through a bounded ready-job request.
bool material_inspector::poll_preview(jobs::job_system& jobs, const diagnostics::services& sinks)
{
    const auto* state = current();
    const auto desired = state ? state->current.texture() : std::nullopt;
    if (!desired && !image_revision_)
    {
        return false;
    }

    bool changed = false;
    try
    {
        const auto revision =
            desired ? std::optional{std::pair{*desired, record(*desired).revision}} : std::nullopt;
        if (revision != image_revision_)
        {
            image_cache_.reset();
            image_source_.reset();
            pixels_.reset();
            image_failed_ = false;
            image_revision_ = revision;
            changed = true;
            if (desired)
            {
                const auto& texture = record(*desired);
                const streaming::file_snapshot source{repository_.locate(texture.source)};
                if (!source.size() || source.size() > 16ULL * 1024 * 1024 ||
                    (texture.byte_size && source.size() != texture.byte_size))
                {
                    throw std::invalid_argument("Missing, changed or oversized preview texture");
                }

                streaming::streamer_limits limits;
                limits.max_read_bytes = 16ULL * 1024 * 1024;
                image_source_ = std::make_unique<streaming::asset_streamer>(
                    jobs, streaming::asset_catalog{{"preview", source}}, limits, nullptr, sinks);
                image_cache_ = std::make_unique<ui_images::image_cache>(
                    *image_source_, renderer_content::make_image_decoder());
                image_request_ =
                    image_cache_->request({"preview", 0, static_cast<std::size_t>(source.size())});
            }
        }

        if (image_cache_ && !pixels_ && !image_failed_)
        {
            image_cache_->poll();
            const auto snapshot = image_cache_->snapshot();
            if (const auto* result = snapshot.find(image_request_))
            {
                if (result->error)
                {
                    std::rethrow_exception(result->error);
                }

                pixels_ = result->pixels;
                changed |= static_cast<bool>(pixels_);
            }
        }
    }
    catch (const std::exception& error)
    {
        if (!image_failed_)
        {
            image_failed_ = true;
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.material",
                               error.what());
            return true;
        }
    }

    return changed;
}
} // namespace atlas::editor
