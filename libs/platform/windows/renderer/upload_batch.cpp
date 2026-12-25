/** @file @brief Bounded staging ring and atomic multi-resource upload commands. */
#include "native_resources.hpp"
#include <cstring>

namespace atlas::renderer::detail
{
namespace
{
/// @brief Stack-owned D3D12 padding data for a validated 2D mip chain.
struct upload_layout
{
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, D3D12_REQ_MIP_LEVELS>
        footprints{};                                     ///< Native aligned offsets and pitches.
    std::array<UINT, D3D12_REQ_MIP_LEVELS> rows{};        ///< Row count of each mip.
    std::array<UINT64, D3D12_REQ_MIP_LEVELS> row_bytes{}; ///< Tight row width in bytes.
    UINT64 size = 0;   ///< Total required staging bytes, including padding.
    UINT64 offset = 0; ///< Absolute offset within the upload ring.
    UINT levels = 0;   ///< Zero represents a byte buffer.

    /// @brief Copy the caller's tight levels into their native row and placement alignment.
    void pack(std::byte* destination, std::span<const std::byte> source) const
    {
        if (levels == 0)
        {
            std::memcpy(destination + offset, source.data(), source.size());
            return;
        }

        for (UINT level = 0; level < levels; ++level)
        {
            auto* output = destination + offset + footprints.at(level).Offset;
            const auto pitch = footprints.at(level).Footprint.RowPitch;
            const auto tight = static_cast<std::size_t>(row_bytes.at(level));
            for (UINT row = 0; row < rows.at(level); ++row)
            {
                std::memcpy(output + static_cast<std::size_t>(row) * pitch, source.data(), tight);
                source = source.subspan(tight);
            }
        }
    }

    /// @brief Encode one GPU copy per level into the same atomic upload batch.
    void copy(ID3D12GraphicsCommandList& commands, ID3D12Resource& output,
              ID3D12Resource& staging) const
    {
        if (levels == 0)
        {
            commands.CopyBufferRegion(&output, 0, &staging, offset, size);
            return;
        }

        for (UINT level = 0; level < levels; ++level)
        {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = &staging;
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = footprints.at(level);
            source.PlacedFootprint.Offset += offset;
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = &output;
            destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.SubresourceIndex = level;
            commands.CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        }
    }
};

/// @brief Try the current tail and then zero without overlapping any protected range.
std::pair<std::uint64_t, std::uint64_t> place_uploads(std::span<upload_layout> layouts,
                                                      std::span<const transfer_batch> pending,
                                                      const resource_limits& limits,
                                                      std::uint64_t cursor)
{
    const auto capacity = limits.max_staging_bytes;
    // Try the remaining tail, then wrap once. Never overwrite an uncompleted batch.
    const auto place = [&](std::uint64_t start) -> std::uint64_t
    {
        auto end = start;
        for (auto& layout : layouts)
        {
            if (layout.levels != 0)
            {
                const auto padding = (512 - end % 512) % 512;
                if (padding > capacity - end)
                {
                    return 0;
                }

                end += padding;
            }

            if (layout.size > capacity - end)
            {
                return 0;
            }

            layout.offset = end;
            end += layout.size;
        }

        for (const auto& batch : pending)
        {
            if (batch.bytes != 0 && start < batch.offset + batch.bytes && batch.offset < end)
            {
                return 0;
            }
        }

        return end;
    };
    auto start = cursor;
    auto end = place(start);
    if (end == 0)
    {
        start = 0;
        end = place(start);
    }

    if (end == 0)
    {
        return {};
    }

    return {start, end};
}

/// @brief Resolve copy footprints before laying out the protected ring allocation.
void describe_uploads(ID3D12Device& gpu, std::span<const gpu_upload> requests,
                      std::pmr::vector<upload_layout>& layouts)
{
    layouts.resize(requests.size());
    for (std::size_t index = 0; index < requests.size(); ++index)
    {
        const auto native = std::static_pointer_cast<native_resource>(requests[index].resource);
        auto& layout = layouts[index];
        layout.size = requests[index].bytes.size();
        if (native->description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D)
        {
            layout.levels = native->description.MipLevels;
            gpu.GetCopyableFootprints(&native->description, 0, layout.levels, 0,
                                      layout.footprints.data(), layout.rows.data(),
                                      layout.row_bytes.data(), &layout.size);
        }
    }
}
} // namespace

/// @brief Snapshot into a free contiguous range, then publish a single queue fence.
resource_result<std::uint64_t> native_resources::upload(std::span<const gpu_upload> requests,
                                                        std::stop_token cancellation)
{
    const auto ready = refresh();
    if (const auto* error = ready.error_if())
    {
        return resource_result<std::uint64_t>::failure(*error);
    }

    if (pending.size() >= limits.max_transfers)
    {
        return resource_result<std::uint64_t>::failure(resource_errc::capacity_exceeded);
    }

    std::pmr::vector<upload_layout> layouts{context->memory.get()};
    describe_uploads(*context->gpu.Get(), requests, layouts);
    const auto [start, end] = place_uploads(layouts, pending, limits, upload_cursor);
    if (end == 0)
    {
        return resource_result<std::uint64_t>::failure(resource_errc::staging_budget);
    }

    transfer_batch batch{context->memory.get()};
    const auto begun = begin(batch, requests.front().resource, end - start);
    if (const auto* error = begun.error_if())
    {
        return resource_result<std::uint64_t>::failure(*error);
    }

    batch.destinations.reserve(requests.size());
    for (const auto& request : requests)
    {
        batch.destinations.push_back(request.resource);
    }

    if (cancellation.stop_requested())
    {
        return resource_result<std::uint64_t>::failure(resource_errc::cancelled);
    }

    if (!upload_ring)
    {
        upload_ring = allocate(buffer_desc(limits.max_staging_bytes), D3D12_HEAP_TYPE_UPLOAD,
                               D3D12_RESOURCE_STATE_GENERIC_READ);
    }

    if (!upload_ring)
    {
        return resource_result<std::uint64_t>::failure(resource_errc::backend_failed);
    }

    auto* staging = upload_ring->GetResource();
    void* mapped = nullptr;
    const D3D12_RANGE empty{0, 0};
    if (FAILED(staging->Map(0, &empty, &mapped)))
    {
        return resource_result<std::uint64_t>::failure(resource_errc::backend_failed);
    }

    for (std::size_t index = 0; index < requests.size(); ++index)
    {
        layouts[index].pack(static_cast<std::byte*>(mapped), requests[index].bytes);
    }

    const D3D12_RANGE written{static_cast<SIZE_T>(start), static_cast<SIZE_T>(end)};
    staging->Unmap(0, &written);

    for (std::size_t index = 0; index < requests.size(); ++index)
    {
        const auto& request = requests[index];
        const auto native = std::static_pointer_cast<native_resource>(request.resource);
        const bool texture = layouts[index].levels != 0;
        barrier(*batch.commands.Get(), native->get(), native_state(request.before, texture),
                D3D12_RESOURCE_STATE_COPY_DEST);
        layouts[index].copy(*batch.commands.Get(), *native->get(), *staging);
        barrier(*batch.commands.Get(), native->get(), D3D12_RESOURCE_STATE_COPY_DEST,
                native_state(resource_state::shader_read, texture));
    }

    // This is the last cancellation point; submitted GPU work always retains its fence.
    if (cancellation.stop_requested())
    {
        return resource_result<std::uint64_t>::failure(resource_errc::cancelled);
    }

    batch.bytes = end - start;
    batch.offset = start;
    auto fence = submit(std::move(batch));
    if (!fence.has_value())
    {
        return fence;
    }

    upload_cursor = end;
    ++upload_submissions;
    return fence;
}
} // namespace atlas::renderer::detail
