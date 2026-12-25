/** @file @brief Coordinator-owned bounded pools of exclusive command-recording contexts. */
#include "native_passes.hpp"

namespace atlas::renderer::detail
{
namespace
{
/// @brief Allocate an independent list/allocator and CPU attachment heaps before scheduling.
bool initialize(pass_batch& batch, native_device& device, std::uint32_t capacity)
{
    auto* gpu = device.gpu.Get();
    if (FAILED(gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                           IID_PPV_ARGS(&batch.allocator))))
    {
        return false;
    }

    if (FAILED(gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, batch.allocator.Get(),
                                      nullptr, IID_PPV_ARGS(&batch.commands))))
    {
        return false;
    }

    if (FAILED(batch.commands->Close()))
    {
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.NumDescriptors = capacity;
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if (FAILED(gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&batch.colors))))
    {
        return false;
    }

    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    if (FAILED(gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&batch.depths))))
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Reserve frame metadata so retention cannot allocate after GPU execution.
native_passes::native_passes(std::shared_ptr<native_resources> store, pass_limits budgets)
    : resources(std::move(store)), limits(budgets), pending(resources->memory()),
      reusable(resources->memory())
{
    pending.reserve(limits.max_frames);
    reusable.reserve(limits.max_frames);
}

/// @brief Move completed frames to the reusable pool without waiting for the GPU.
void native_passes::collect(std::uint64_t done)
{
    for (auto iterator = pending.begin(); iterator != pending.end();)
    {
        if (iterator->fence > done)
        {
            ++iterator;
            continue;
        }

        if (const auto sample = iterator->timer.collect(*resources->context, timings))
        {
            ++timings.completed_frames;
            timings.last_duration_us = *sample;
        }

        reusable.push_back(std::move(*iterator));
        iterator = pending.erase(iterator);
    }
}

/// @brief Reset contexts only after their shared fence has completed.
recording_result native_passes::begin(pass_frame& frame, std::size_t count)
{
    if (pending.size() >= limits.max_frames)
    {
        return recording_result::failure(recording_errc::capacity_exceeded);
    }

    if (!reusable.empty())
    {
        frame = std::move(reusable.back());
        reusable.pop_back();
    }

    frame.batches.reserve(limits.max_recording_batches);
    while (frame.batches.size() < count)
    {
        frame.batches.emplace_back();
        if (!initialize(frame.batches.back(), *resources->context, limits.max_passes))
        {
            return recording_result::failure(recording_errc::backend_failed);
        }
    }

    for (std::size_t index = 0; index < count; ++index)
    {
        auto& batch = frame.batches[index];
        if (FAILED(batch.allocator->Reset()))
        {
            return recording_result::failure(recording_errc::backend_failed);
        }

        if (FAILED(batch.commands->Reset(batch.allocator.Get(), nullptr)))
        {
            return recording_result::failure(recording_errc::backend_failed);
        }

        batch.bindings = {};
    }

    return recording_result::success();
}
} // namespace atlas::renderer::detail
