/** @file @brief Bounded upload admission and fence-safe reclamation of unwanted image owners. */
#include "residency_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui_images
{
/// @brief The fallback and all upload owners use the caller's existing graphics domain.
image_renderer::impl::impl(renderer::resource_store& store, renderer::pass_renderer& passes,
                           residency_limits policy,
                           std::shared_ptr<std::pmr::memory_resource> resource,
                           diagnostics::services services)
    : resources(store), limits(policy), memory(std::move(resource)),
      destinations(std::move(services)), entries(0, memory.get()), wanted(0, memory.get())
{
    auto created = ui_renderer::paint_renderer::create(resources, passes, memory, destinations);
    if (!created.has_value())
    {
        return;
    }

    painter = std::move(*created.value_if());
    entries.reserve(limits.max_images);
    wanted.reserve(limits.max_images);
    auto image = std::make_shared<renderer_content::image_data>(memory);
    image->width = image->height = 1;
    image->pixels = {std::byte{128}, std::byte{128}, std::byte{128}, std::byte{255}};
    auto placeholder =
        renderer_content::texture_upload::create(resources, std::move(image), destinations);
    if (!placeholder.has_value())
    {
        return;
    }

    fallback = std::move(*placeholder.value_if());
    stats.resident_bytes = stats.peak_resident_bytes = 4;
}

/// @brief Wrong-thread callers never touch the native store or mutable admission metadata.
bool image_renderer::impl::check() const noexcept
{
    return jobs::is_coordinator_thread() && owner == std::this_thread::get_id() && !busy;
}

/// @brief Bounded linear metadata search avoids per-widget GPU ownership/control blocks.
resident_image* image_renderer::impl::find(std::uint64_t key)
{
    const auto it = std::find_if(entries.begin(), entries.end(),
                                 [key](const auto& value)
                                 {
                                     return value.key == key;
                                 });
    return it == entries.end() ? nullptr : &*it;
}

/// @brief Retiring logical budget cannot be reused while an upload or sampled frame is in flight.
bool image_renderer::impl::collect()
{
    diagnostics::operation_measurement scope{destinations, {"ui.images.gpu.collect", "ui.cpu"}};
    for (auto it = entries.begin(); it != entries.end();)
    {
        if (it->upload && it->view.owner == 0 && it->upload->ready())
        {
            const auto binding = it->upload->binding();
            if (!binding.has_value())
            {
                scope.fail();
                return false;
            }

            it->view = binding.value_if()->view;
        }

        const bool initialized = !it->upload || it->view.owner != 0;
        if (!it->wanted && initialized &&
            (it->last_use.value == 0 || resources.try_collect(it->last_use).has_value()))
        {
            stats.resident_bytes -= it->bytes;
            it = entries.erase(it);
        }
        else
        {
            ++it;
        }
    }

    if (!resources.try_collect().has_value())
    {
        scope.fail();
        return false;
    }

    return true;
}

/// @brief Unknown/pending/failed CPU keys need no upload: submission resolves them to fallback.
bool image_renderer::impl::prepare(const frame_payload& frame)
{
    diagnostics::operation_measurement scope{destinations, {"ui.images.gpu.prepare", "ui.cpu"}};
    wanted.clear();
    for (const auto& quad : frame.geometry().quads)
    {
        if (quad.texture != 0)
        {
            wanted.push_back(quad.texture);
        }
    }

    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    for (auto& entry : entries)
    {
        const auto* source = frame.images.find(entry.key);
        entry.wanted = source && source->status == image_status::decoded && source->pixels &&
                       std::binary_search(wanted.begin(), wanted.end(), entry.key);
    }

    if (!collect())
    {
        scope.fail();
        return false;
    }

    stats.deferred = 0;
    std::size_t admitted = 0;
    for (const auto key : wanted)
    {
        const auto* source = frame.images.find(key);
        if (find(key) || !source || source->status != image_status::decoded || !source->pixels)
        {
            continue;
        }

        const auto bytes = source->pixels->pixels.size();
        if (entries.size() == limits.max_images || admitted == limits.max_uploads_per_frame ||
            bytes > limits.max_resident_bytes - stats.resident_bytes)
        {
            ++stats.deferred;
            continue;
        }

        ++admitted;
        auto upload =
            renderer_content::texture_upload::create(resources, source->pixels, destinations);
        if (upload.has_value())
        {
            entries.push_back({key, std::move(*upload.value_if()), bytes, {}, true, false});
            stats.resident_bytes += bytes;
            stats.peak_resident_bytes = std::max(stats.peak_resident_bytes, stats.resident_bytes);
        }
        else if (*upload.error_if() == renderer::resource_errc::capacity_exceeded ||
                 *upload.error_if() == renderer::resource_errc::allocation_budget)
        {
            ++stats.deferred;
        }
        else if (*upload.error_if() == renderer::resource_errc::backend_failed)
        {
            scope.fail();
            return false;
        }
        else
        {
            entries.push_back({key, {}, 0, {}, true, true});
            diagnostics::write(destinations, diagnostics::log_level::warning, "ui.images",
                               "Image upload rejected, retaining placeholder");
        }
    }

    stats.images = entries.size();
    stats.failed = static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(),
                                                          [](const auto& entry)
                                                          {
                                                              return entry.failed;
                                                          }));
    return true;
}
} // namespace atlas::ui_images
