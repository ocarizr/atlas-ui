/** @file @brief Separate cache leases, snapshot metadata and GPU residency. */
#include "../consumer_support/probe_resource.hpp"
#include "census.hpp"
#include "geometry.hpp"
#include <algorithm>
#include <atlas/ui_images/image_renderer.hpp>
#include <thread>

namespace
{
using namespace atlas;
using namespace atlas::ui_images;
using namespace atlas::presentation;
constexpr std::size_t payload = std::size_t{64} * 64 * 4; ///< One tight 64 by 64 RGBA8 page.

/// @brief Deterministic output on the streamer's actual ready job, without a codec heap.
class solid_decoder final : public renderer_content::image_decoder
{
  public:
    renderer_content::decoded_image decode(std::span<const std::uint8_t> encoded,
                                           const renderer_content::image_limits& limits,
                                           std::shared_ptr<std::pmr::memory_resource> memory,
                                           std::stop_token stop) const override
    {
        using namespace renderer_content;
        if (stop.stop_requested() || encoded.size() != 1)
        {
            return decoded_image::failure(decode_errc::cancelled);
        }

        auto data = prepare_image(64, 64, limits, std::move(memory));
        if (!data.has_value())
        {
            return decoded_image::failure(*data.error_if());
        }

        std::fill((*data.value_if())->pixels.begin(), (*data.value_if())->pixels.end(),
                  static_cast<std::byte>(encoded.front()));
        return decoded_image::success(std::move(*data.value_if()));
    } ///< Replicate one streamed byte across the entire output.
};

/// @brief Coordinator polling is outside the snapshot census.
bool settle(image_cache& cache, jobs::job_system& pool)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (!cache.poll())
        {
            return false;
        }

        const auto frame = cache.snapshot();
        if (std::ranges::all_of(frame.entries(),
                                [](const auto& entry)
                                {
                                    return entry.status == image_status::decoded;
                                }))
        {
            return pool.try_wait_idle().has_value();
        }

        std::this_thread::yield();
    }

    return false;
}

#if defined(ATLAS_PRESENTATION_NATIVE)
/// @brief Only two of four wanted pages fit. Replace both and drain back to the fallback.
bool residency(const image_frame& pages)
{
    offscreen gpu;
    if (!gpu.initialize())
    {
        return false;
    }

    constexpr auto ceiling = payload * 2 + 4;
    image_renderer images{gpu.resources, gpu.passes, {4, ceiling, 1}};
    if (!images.valid() || !gpu.drain() || !images.ready())
    {
        return false;
    }

    std::cout << "first,wanted,resident,peak,deferred,drawn,charged\n";
    const auto render = [&](std::span<const image_entry> entries)
    {
        std::vector<ui::paint_quad> quads;
        for (const auto& entry : entries)
        {
            quads.push_back(square(entry.key));
        }

        const frame_payload frame{viewport, std::move(quads), pages};
        if (!images.submit(frame, gpu.target, {16, 16}).has_value() || !gpu.drain() ||
            !images.collect())
        {
            return false;
        }

        const auto stats = images.statistics();
        const auto native = gpu.resources.try_statistics();
        if (!native.has_value())
        {
            return false;
        }

        std::cout << (entries.empty() ? 0 : entries.front().key) << ',' << entries.size() << ','
                  << stats.resident_bytes << ',' << stats.peak_resident_bytes << ','
                  << stats.deferred << ',' << stats.drawn_images << ','
                  << native.value_if()->allocation_bytes << '\n';
        return stats.peak_resident_bytes <= ceiling && !stats.failed &&
               stats.resident_bytes == 4 + stats.images * payload;
    };
    const auto all = pages.entries();
    const auto last = all.last(2);
    return render(all) && images.statistics().deferred == 3 && render(all) && render(all) &&
           images.statistics().drawn_images == 2 && images.statistics().deferred == 2 &&
           render(last) && images.statistics().images == 1 && render(last) && render(last) &&
           images.statistics().drawn_images == 2 && render({}) &&
           images.statistics().resident_bytes == 4;
}
#endif

/// @brief Release all cache keys while several immutable metadata snapshots still alias the pixels.
bool retain(image_cache& cache, jobs::job_system& pool, benchmarks::probe_resource& memory)
{
    const auto setup = memory.live.load();
    const auto first = cache.request({"solid", 0, 1}, {64, payload * 2});
    if (!first.has_value() || !settle(cache, pool) || cache.statistics().reserved_bytes != payload)
    {
        return false;
    }

    for (unsigned i = 0; i < 3; ++i)
    {
        if (!cache.request({"solid", 0, 1}, {64, payload}).has_value())
        {
            return false;
        }
    }

    if (!settle(cache, pool) || cache.statistics().reserved_bytes != 4 * payload)
    {
        return false;
    }

    const auto decoded = memory.live.load();
    census copies;
    std::array<image_frame, 8> frames;
    for (auto& frame : frames)
    {
        frame = cache.snapshot();
        if (frame.entries().size() != 4)
        {
            return false;
        }

        for (std::size_t i = 0; i < 4; ++i)
        {
            const auto& entry = frame.entries()[i];
            if (!entry.pixels || entry.pixels != frames.front().entries()[i].pixels ||
                entry.pixels->pixels.size() != payload)
            {
                return false;
            }
        }
    }

    const auto snapshot = copies.close();
    const auto full = memory.live.load();
    for (const auto& entry : frames.front().entries())
    {
        if (!cache.release(entry.key).has_value())
        {
            return false;
        }
    }

    const auto denied = cache.request({"solid", 0, 1}, {64, payload});
    if (!denied.error_if() || *denied.error_if() != image_cache_errc::byte_limit ||
        cache.statistics().images)
    {
        return false;
    }

    for (std::size_t i = 1; i < frames.size(); ++i)
    {
        frames[i] = {};
    }

    const auto retained = cache.statistics();
    const auto one = memory.live.load();
    std::cout << "setup,decoded,full,one,reserved,peak,calls,requested,snapshot_peak,us\n"
              << setup << ',' << decoded << ',' << full << ',' << one << ','
              << retained.reserved_bytes << ',' << retained.peak_reserved_bytes << ','
              << snapshot.calls << ',' << snapshot.requested << ',' << snapshot.peak << ','
              << copies.elapsed << '\n';
    if (retained.reserved_bytes != 4 * payload || retained.peak_reserved_bytes != 4 * payload ||
        full - decoded != (one - decoded) * frames.size() ||
        !within_budget("snapshot metadata", full - decoded, frames.size() * 4 * 112) ||
        !within_budget("snapshot owners", snapshot.peak, frames.size() * 96))
    {
        return false;
    }

#if defined(ATLAS_PRESENTATION_NATIVE)
    if (!residency(frames.front()))
    {
        return false;
    }
#endif
    frames.front() = {};
    if (!copies.balanced() || cache.statistics().reserved_bytes || memory.live != setup)
    {
        return false;
    }

    const auto retry = cache.request({"solid", 0, 1}, {64, payload});
    return retry.has_value() && cache.cancel(*retry.value_if()).has_value() &&
           cache.release(*retry.value_if()).has_value();
}
} // namespace

/// @brief Keep the allocator alive through cache destruction, streaming shutdown and worker join.
int main()
{
    const auto memory = std::make_shared<benchmarks::probe_resource>();
    {
        jobs::job_system pool{2};
        const auto bytes =
            std::make_shared<const streaming::asset_bytes>(streaming::asset_bytes{255});
        streaming::asset_streamer stream{pool, {{"solid", streaming::memory_asset{bytes}}}};
        image_cache cache{stream, std::make_shared<solid_decoder>(), {4, 4 * payload}, memory};
        if (!cache.valid() || !retain(cache, pool, *memory))
        {
            std::cerr << "Image retention or residency check failed\n";
            return 1;
        }
    }
    std::cout << "pmr_peak,closed\n" << memory->peak.load() << ',' << memory->live.load() << '\n';
    return memory->live ? 1 : 0;
}
