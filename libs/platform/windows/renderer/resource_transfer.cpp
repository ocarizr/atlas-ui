/** @file @brief Bounded full-resource uploads and explicit single-queue state transitions. */
#include "native_resources.hpp"
#include <cstring>

namespace atlas::renderer::detail
{

/// @brief Translate supported platform-neutral states to the selected D3D12 resource kind.
D3D12_RESOURCE_STATES native_state(resource_state state, bool texture)
{
    switch (state)
    {
        case resource_state::copy_destination:
            return D3D12_RESOURCE_STATE_COPY_DEST;
        case resource_state::copy_source:
            return D3D12_RESOURCE_STATE_COPY_SOURCE;
        case resource_state::render_target:
            return D3D12_RESOURCE_STATE_RENDER_TARGET;
        case resource_state::depth_write:
            return D3D12_RESOURCE_STATE_DEPTH_WRITE;
        case resource_state::shader_read:
            return texture ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
                           : D3D12_RESOURCE_STATE_GENERIC_READ;
    }

    throw std::invalid_argument("unsupported GPU resource state");
}

/// @brief Record only nonredundant whole-resource state transitions.
void barrier(ID3D12GraphicsCommandList& commands, ID3D12Resource* resource,
             D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    if (before == after)
    {
        return;
    }

    D3D12_RESOURCE_BARRIER value{};
    value.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    value.Transition.pResource = resource;
    value.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    value.Transition.StateBefore = before;
    value.Transition.StateAfter = after;
    commands.ResourceBarrier(1, &value);
}

/// @brief Reuse completed command objects or lazily create within the bounded transfer capacity.
transfer_batch native_resources::begin(const std::shared_ptr<gpu_resource>& destination,
                                       std::uint64_t upload_bytes)
{
    collect(completed());
    if (pending.size() >= limits.max_transfers)
    {
        throw std::overflow_error("GPU transfer slots exhausted");
    }

    if (upload_bytes > limits.max_staging_bytes - staging_bytes)
    {
        throw std::length_error("GPU upload staging budget exhausted");
    }

    transfer_batch batch{context->memory.get()};
    if (!reusable.empty())
    {
        batch = std::move(reusable.back());
        reusable.pop_back();
        check(batch.allocator->Reset(), "reset completed transfer allocator");
        check(batch.commands->Reset(batch.allocator.Get(), nullptr), "reset transfer commands");
    }
    else
    {
        check(context->gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   IID_PPV_ARGS(&batch.allocator)),
              "create transfer allocator");
        check(context->gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                              batch.allocator.Get(), nullptr,
                                              IID_PPV_ARGS(&batch.commands)),
              "create transfer commands");
    }

    batch.destination = destination;
    return batch;
}

/// @brief Execute and retain command resources after all potentially allocating admission steps.
std::uint64_t native_resources::submit(transfer_batch batch)
{
    check(batch.commands->Close(), "finish resource commands");
    ID3D12CommandList* lists[]{batch.commands.Get()};
    context->queue->ExecuteCommandLists(1, lists);
    try
    {
        batch.fence = context->signal();
    }
    catch (...)
    {
        context->drain_noexcept();
        throw;
    }

    const auto fence = batch.fence;
    staging_bytes += batch.bytes;
    pending.push_back(std::move(batch));
    return fence;
}

/// @brief Schedule an explicit native state change and extend the resource lifetime.
std::uint64_t native_resources::transition(const std::shared_ptr<gpu_resource>& resource,
                                           resource_state before, resource_state after)
{
    auto batch = begin(resource);
    const auto native = std::static_pointer_cast<native_resource>(resource);
    const bool texture = native->description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    barrier(*batch.commands.Get(), native->get(), native_state(before, texture),
            native_state(after, texture));
    return submit(std::move(batch));
}
} // namespace atlas::renderer::detail
