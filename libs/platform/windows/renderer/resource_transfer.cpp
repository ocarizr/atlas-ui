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

    // Public state admission rejects unknown values before translation.
    return D3D12_RESOURCE_STATE_COMMON;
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
resource_result<void> native_resources::begin(transfer_batch& batch,
                                              const std::shared_ptr<gpu_resource>& destination,
                                              std::uint64_t upload_bytes)
{
    auto ready = refresh();
    if (!ready.has_value())
    {
        return ready;
    }

    if (pending.size() >= limits.max_transfers)
    {
        return resource_result<void>::failure(resource_errc::capacity_exceeded);
    }

    if (upload_bytes > limits.max_staging_bytes - staging_bytes)
    {
        return resource_result<void>::failure(resource_errc::staging_budget);
    }

    if (!reusable.empty())
    {
        batch = std::move(reusable.back());
        reusable.pop_back();
        if (FAILED(batch.allocator->Reset()))
        {
            return resource_result<void>::failure(resource_errc::backend_failed);
        }

        if (FAILED(batch.commands->Reset(batch.allocator.Get(), nullptr)))
        {
            return resource_result<void>::failure(resource_errc::backend_failed);
        }
    }
    else
    {
        if (FAILED(context->gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                        IID_PPV_ARGS(&batch.allocator))))
        {
            return resource_result<void>::failure(resource_errc::backend_failed);
        }

        if (FAILED(context->gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                   batch.allocator.Get(), nullptr,
                                                   IID_PPV_ARGS(&batch.commands))))
        {
            return resource_result<void>::failure(resource_errc::backend_failed);
        }
    }

    batch.destination = destination;
    return resource_result<void>::success();
}

/// @brief Execute and retain command resources after all potentially allocating admission steps.
resource_result<std::uint64_t> native_resources::submit(transfer_batch batch)
{
    using submission = resource_result<std::uint64_t>; ///< Fence protecting recorded commands.
    if (context->next_fence >= UINT64_MAX - 1)
    {
        return submission::failure(resource_errc::timeline_exhausted);
    }

    if (FAILED(batch.commands->Close()))
    {
        return submission::failure(resource_errc::backend_failed);
    }

    ID3D12CommandList* lists[]{batch.commands.Get()};
    context->queue->ExecuteCommandLists(1, lists);
    const auto issued = context->try_signal();
    if (!issued.has_value())
    {
        context->drain_noexcept();
        return submission::failure(context->health().lost() ? resource_errc::device_lost
                                                            : resource_errc::backend_failed);
    }

    batch.fence = *issued.value_if();
    const auto fence = batch.fence;
    staging_bytes += batch.bytes;
    pending.push_back(std::move(batch));
    return submission::success(fence);
}

/// @brief Schedule an explicit native state change and extend the resource lifetime.
resource_result<std::uint64_t>
native_resources::transition(const std::shared_ptr<gpu_resource>& resource, resource_state before,
                             resource_state after)
{
    transfer_batch batch{context->memory.get()};
    const auto begun = begin(batch, resource);
    if (const auto* error = begun.error_if())
    {
        return resource_result<std::uint64_t>::failure(*error);
    }

    const auto native = std::static_pointer_cast<native_resource>(resource);
    const bool texture = native->description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    barrier(*batch.commands.Get(), native->get(), native_state(before, texture),
            native_state(after, texture));
    return submit(std::move(batch));
}
} // namespace atlas::renderer::detail
