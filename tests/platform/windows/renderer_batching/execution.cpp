/** @file @brief Identical bindings and painter order across experimental native draw forms. */
#include "study.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>

namespace atlas::renderer::benchmarks
{
/// @brief Wait outside the measured CPU scope and reuse storage only after completion.
study::measurement study::submit(const prepared_geometry& input, scenario shape, UINT count,
                                 const std::stop_token& stop)
{
    if (stop.stop_requested())
    {
        throw std::runtime_error("batching study cancelled before recording");
    }

    const auto start = std::chrono::steady_clock::now();
    check(allocator_->Reset(), "reset study allocator after completion");
    check(commands_->Reset(allocator_.Get(), nullptr), "reset study list");
    const auto color = colors_->GetCPUDescriptorHandleForHeapStart();
    const auto depth = depths_->GetCPUDescriptorHandleForHeapStart();
    commands_->OMSetRenderTargets(1, &color, FALSE, shape.depth ? &depth : nullptr);
    constexpr float clear[]{0.0625F, 0.125F, 0.25F, 1};
    commands_->ClearRenderTargetView(color, clear, 0, nullptr);
    if (shape.depth)
    {
        commands_->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
    }

    commands_->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
    const auto draws = record_draws(input, shape, count);
    commands_->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
    commands_->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2,
                                timestamps_->GetResource(), 0);
    check(commands_->Close(), "close study list");
    ID3D12CommandList* lists[]{commands_.Get()};
    device_->queue->ExecuteCommandLists(1, lists);
    ++submissions_;
    const auto fence = device_->signal();
    const double cpu =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    device_->wait(fence);
    const D3D12_RANGE range{0, 2 * sizeof(UINT64)};
    void* mapped = nullptr;
    check(timestamps_->GetResource()->Map(0, &range, &mapped), "map completed study timestamps");
    std::array<UINT64, 2> ticks{};
    std::memcpy(ticks.data(), mapped, sizeof(ticks));
    const D3D12_RANGE empty{0, 0};
    timestamps_->GetResource()->Unmap(0, &empty);
    if (ticks[1] < ticks[0] || frequency_ == 0)
    {
        throw std::runtime_error("invalid study GPU timestamps");
    }

    return {cpu, static_cast<double>(ticks[1] - ticks[0]) * 1e6 / static_cast<double>(frequency_),
            draws};
}

/// @brief Emit contiguous state runs without sorting or crossing resource/clip boundaries.
UINT study::record_draws(const prepared_geometry& input, scenario shape, UINT count)
{
    ID3D12DescriptorHeap* heaps[]{resources_->descriptors.Get()};
    commands_->SetDescriptorHeaps(1, heaps);
    graphics_state_cache cache;
    graphics_draw_state bindings;
    bindings.pipeline = input.pipeline->state.Get();
    bindings.root = input.pipeline->root.Get();
    bindings.transform = draw_packet{}.transform;
    bindings.tint = {1, 1, 1, 1};
    bindings.viewport = {0, 0, static_cast<float>(target_size), static_cast<float>(target_size),
                         0, 1};
    bindings.vertices = {native(input.vertices)->GetGPUVirtualAddress(),
                         static_cast<UINT>(native(input.vertices)->GetDesc().Width),
                         sizeof(vertex)};
    if (input.indices)
    {
        const D3D12_INDEX_BUFFER_VIEW view{
            native(input.indices)->GetGPUVirtualAddress(),
            static_cast<UINT>(native(input.indices)->GetDesc().Width), DXGI_FORMAT_R32_UINT};
        commands_->IASetIndexBuffer(&view);
    }

    UINT draws = 0;
    for (UINT begin = 0; begin < count;)
    {
        const auto group = begin / shape.run;
        const auto take = input.mode == strategy::packets
                              ? 1U
                              : std::min(count - begin, shape.run - begin % shape.run);
        const LONG inset = group % 2 == 0 ? 0 : 8;
        bindings.scissor = {inset, inset, static_cast<LONG>(target_size) - inset,
                            static_cast<LONG>(target_size) - inset};
        if (shape.textured)
        {
            auto handle = resources_->descriptors->GetGPUDescriptorHandleForHeapStart();
            handle.ptr +=
                static_cast<UINT64>(group % 2) * device_->gpu->GetDescriptorHandleIncrementSize(
                                                     D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            bindings.texture = handle;
        }

        cache.bind(*commands_.Get(), bindings);
        if (input.mode == strategy::indexed)
        {
            commands_->DrawIndexedInstanced(take * 6, 1, begin * 6, 0, 0);
        }
        else if (input.mode == strategy::instanced)
        {
            commands_->DrawInstanced(6, take, 0, begin);
        }
        else
        {
            commands_->DrawInstanced(take * 6, 1, begin * 6, 0);
        }

        ++draws;
        begin += take;
    }

    return draws;
}
} // namespace atlas::renderer::benchmarks
