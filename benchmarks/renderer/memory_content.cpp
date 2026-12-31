/** @file @brief Measure WIC input copying, pixel ownership and fenced staging independently. */
#include "../consumer_support/probe_resource.hpp"
#include "../jobs_diagnostics/memory_counter.hpp"
#include <atlas/renderer_content/gpu_content.hpp>
#include <iostream>

namespace atlas::renderer_jobs::benchmarks
{
namespace
{
using namespace jobs_diagnostics::benchmarks;
using namespace renderer_content;

/// @brief Black 24-bit BMP with DWORD-padded rows, generated outside the measured window.
std::vector<std::uint8_t> bitmap(std::uint32_t side)
{
    const auto stride = ((side * 3 + 3) / 4) * 4;
    std::vector<std::uint8_t> bytes(54 + stride * side);
    const auto field = [&](std::size_t offset, std::uint32_t value)
    {
        for (unsigned i = 0; i < 4; ++i)
        {
            bytes[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
        }
    };
    bytes[0] = 'B';
    bytes[1] = 'M';
    field(2, static_cast<std::uint32_t>(bytes.size()));
    field(10, 54);
    field(14, 40);
    field(18, side);
    field(22, side);
    bytes[26] = 1;
    bytes[28] = 24;
    return bytes;
}

/// @brief Refuse a checked pixel reservation without falling back to the trusted resource.
struct denied_pixels
{
    std::size_t requested{}; ///< Total bytes that failed admission.
    std::size_t releases{};  ///< No release is valid for a refused block.

    void* try_acquire(std::size_t bytes, std::size_t) noexcept
    {
        requested += bytes;
        return nullptr;
    } ///< Simulate exhausted output storage.

    void release(void*, std::size_t, std::size_t) noexcept
    {
        ++releases;
    } ///< Record unexpected cleanup.
};

/// @brief Check both the policy limit and a failed reservation after WIC opens the input.
bool check_limit(const image_decoder& decoder, std::span<const std::uint8_t> encoded,
                 const std::shared_ptr<atlas::benchmarks::probe_resource>& pixels, std::size_t size)
{
    const auto denied = std::make_shared<denied_pixels>();
    image_limits limit;
    limit.max_decoded_bytes = 4;
    const auto id = begin_memory_census();
    const auto rejected = decoder.decode(encoded, limit, pixels, {});
    limit.max_decoded_bytes = size;
    limit.pixel_storage = streaming::buffer_provider{denied};
    const auto refused = decoder.decode(encoded, limit, pixels, {});
    pause_memory_census();
    const auto retired = read_memory_census(id);
    return rejected.error_if() && *rejected.error_if() == decode_errc::over_budget &&
           !pixels->calls && refused.error_if() &&
           *refused.error_if() == decode_errc::out_of_memory && denied->requested == size &&
           !denied->releases && id && !retired.live && retired.calls == retired.frees;
}

/// @brief Keep the decoded image alive only through the upload owner.
bool transfer(renderer::device& graphics, renderer::resource_store& store,
              const image_decoder& decoder, std::uint32_t side, bool cancel)
{
    const auto encoded = bitmap(side);
    const auto pixels = std::make_shared<atlas::benchmarks::probe_resource>();
    const auto size = std::size_t{side} * side * 4;
    if (!check_limit(decoder, encoded, pixels, size))
    {
        std::cerr << "Decode refusal did not release temporary storage or respect the provider\n";
        return false;
    }

    // MSVC checked iterators allocate a proxy even for an empty PMR vector.
    std::size_t metadata{}, metadata_calls{};
    {
        const image_data empty{pixels};
        metadata = pixels->live;
        metadata_calls = pixels->calls;
    }
    if (pixels->live)
    {
        return false;
    }

    pixels->reset();
    const auto expected = size + metadata;
    const auto id = begin_memory_census();
    auto decoded = decoder.decode(encoded, {}, pixels, {});
    pause_memory_census();
    const auto output = read_memory_census(id);
    if (!id || !decoded.has_value() || pixels->live != expected || pixels->peak != expected ||
        pixels->calls != metadata_calls + 1 || (*decoded.value_if())->pixels.size() != size ||
        (*decoded.value_if())->width != side || (*decoded.value_if())->height != side)
    {
        std::cerr << "Decoded output expected " << expected << " bytes, observed " << pixels->live
                  << " in " << pixels->calls << " requests\n";
        return false;
    }

    auto upload = texture_upload::create(store, *decoded.value_if());
    decoded.value_if()->reset();
    const auto pending = store.try_statistics();
    if (!upload.has_value() || !pending.has_value() || pixels->live != expected)
    {
        return false;
    }

    auto& owner = **upload.value_if();
    if (cancel)
    {
        if (!owner.cancel().has_value() || owner.binding().has_value())
        {
            return false;
        }
    }
    else if (!graphics.try_wait_idle().has_value() || !owner.binding().has_value())
    {
        return false;
    }

    if (pixels->live)
    {
        std::cerr << "The upload owner still holds pixels after completion or cancellation\n";
        return false;
    }

    const auto released = read_memory_census(id);
    const auto observed = store.try_statistics();
    upload.value_if()->reset();
    if (!observed.has_value() || !graphics.try_wait_idle().has_value() ||
        !store.try_collect().has_value())
    {
        return false;
    }

    const auto idle = store.try_statistics();
    const auto& active = *pending.value_if();
    std::cout << side << ',' << cancel << ',' << encoded.size() << ',' << output.calls << ','
              << released.frees << ',' << output.requested << ',' << output.peak << ','
              << output.live << ',' << size << ',' << metadata << ',' << active.allocation_bytes
              << ',' << active.staging_bytes << ',' << active.reserved_heap_bytes << ','
              << observed.value_if()->retired_resources << ',' << observed.value_if()->staging_bytes
              << '\n';
    if (!idle.has_value() || pixels->live || released.live || released.calls != released.frees ||
        active.live_resources != 1 || active.live_descriptors != 1 ||
        active.staging_allocations != 1 ||
        active.staging_bytes > ((side * 4 + 255) / 256) * 256 * side + 511)
    {
        return false;
    }

    const auto& drained = *idle.value_if();
    return !drained.live_resources && !drained.retired_resources && !drained.live_descriptors &&
           !drained.retired_descriptors && !drained.allocation_bytes && !drained.staging_bytes &&
           !drained.pending_transfers && drained.staging_allocations == 1;
}
} // namespace

/// @brief Reuse the ring across successful and cancelled texture transfers.
bool audit_content(renderer::device& graphics)
{
    auto store = renderer::resource_store::try_create(graphics);
    const auto decoder = make_image_decoder();
    if (!store.has_value() || !decoder)
    {
        return false;
    }

    std::cout
        << "side,cancel,encoded,calls,frees,requested,peak,decoded_live,pixels,metadata,charged,"
           "staging,heap,retired,remaining_staging\n";
    for (const auto side : {65U, 512U})
    {
        for (const auto cancel : {false, true})
        {
            if (!transfer(graphics, **store.value_if(), *decoder, side, cancel))
            {
                std::cerr << "Transfer failed for side " << side << ", cancel " << cancel << '\n';
                return false;
            }
        }
    }

    return true;
}
} // namespace atlas::renderer_jobs::benchmarks
