/** @file @brief Swapchain creation, resize and retained lifetime management. */
#include "native_renderer.hpp"
#include "surface_backend.hpp"

namespace atlas::renderer::detail
{
/// @brief Keep the retained queue and target alive across checked initialization.
native_surface::native_surface(std::shared_ptr<native_device> graphics,
                               std::shared_ptr<window::detail::presentation_backend> window,
                               surface_options policy)
    : context(std::move(graphics)), target(std::move(window)), options(policy),
      frames(context->memory.get())
{
}

/// @brief Build a complete swapchain before publishing the surface.
bool native_surface::initialize()
{
    const auto state = target ? target->state() : window::window_state{};
    if (state.close_requested || state.width == 0 || state.height == 0)
    {
        return false;
    }

    extent = {state.width, state.height};
    backing_extent = extent;
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = extent.width;
    description.Height = extent.height;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = options.frame_count;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    description.Scaling = DXGI_SCALING_STRETCH;
    com_ptr<IDXGISwapChain1> created;
    const auto handle = static_cast<HWND>(target->native_handle());
    if (FAILED(context->factory->CreateSwapChainForHwnd(context->queue.Get(), handle, &description,
                                                        nullptr, nullptr, &created)))
    {
        return false;
    }

    if (FAILED(created.As(&swapchain)))
    {
        return false;
    }

    if (FAILED(context->factory->MakeWindowAssociation(handle, DXGI_MWA_NO_ALT_ENTER)))
    {
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = options.frame_count;
    if (FAILED(context->gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views))))
    {
        return false;
    }

    descriptor_size =
        context->gpu->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    frames.resize(options.frame_count);
    for (auto& slot : frames)
    {
        if (FAILED(context->gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                        IID_PPV_ARGS(&slot.allocator))))
        {
            return false;
        }
    }

    if (!create_views())
    {
        return false;
    }

    if (FAILED(context->gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                               frames[0].allocator.Get(), nullptr,
                                               IID_PPV_ARGS(&commands))))
    {
        return false;
    }

    if (FAILED(commands->Close()))
    {
        return false;
    }

    return true;
}

/// @brief Release retained resources on the owner thread after outstanding work completes.
native_surface::~native_surface()
{
    context->drain_noexcept();
}

/// @brief Calculate a CPU descriptor handle using the native descriptor stride.
D3D12_CPU_DESCRIPTOR_HANDLE native_surface::rtv(std::uint32_t index) const
{
    auto handle = views->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(index) * descriptor_size;
    return handle;
}

/// @brief Obtain a descriptor for each current backbuffer.
bool native_surface::create_views()
{
    for (std::uint32_t index = 0; index < options.frame_count; ++index)
    {
        if (FAILED(swapchain->GetBuffer(index, IID_PPV_ARGS(&frames[index].buffer))))
        {
            return false;
        }

        context->gpu->CreateRenderTargetView(frames[index].buffer.Get(), nullptr, rtv(index));
    }

    return true;
}

/// @brief Reject access outside the single graphics coordinator thread.
result<void, resource_errc> native_surface::resize(surface_extent requested)
{
    using resized = result<void, resource_errc>; ///< Resize status.
    if (context->health().lost())
    {
        return resized::failure(resource_errc::device_lost);
    }

    if (requested.width == 0 || requested.height == 0)
    {
        extent = requested;
        has_frame = false;
        return resized::success();
    }

    if (requested.width == backing_extent.width && requested.height == backing_extent.height)
    {
        extent = requested;
        return resized::success();
    }

    if (!context->try_wait_idle().has_value())
    {
        return resized::failure(resource_errc::backend_failed);
    }

    has_frame = false;
    extent = {};
    backing_extent = {};
    for (auto& slot : frames)
    {
        slot.buffer.Reset();
        slot.source_owner.reset();
    }

    if (FAILED(swapchain->ResizeBuffers(options.frame_count, requested.width, requested.height,
                                        DXGI_FORMAT_R8G8B8A8_UNORM, 0)))
    {
        return resized::failure(resource_errc::backend_failed);
    }

    if (!create_views())
    {
        return resized::failure(resource_errc::backend_failed);
    }

    backing_extent = requested;
    extent = requested;
    return resized::success();
}

// The directional state pair follows D3D12; every caller supplies explicit SDK state constants.
/// @brief Record a whole-resource state transition in the exclusive command list.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
void native_surface::transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                                D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    commands->ResourceBarrier(1, &barrier);
}

/// @brief Reject access outside the single graphics coordinator thread.
result<frame_result, resource_errc> native_surface::render(const frame_description& frame)
{
    using rendered =
        result<frame_result, resource_errc>; ///< One presentation status or native rejection.
    if (context->health().lost())
    {
        return rendered::failure(resource_errc::device_lost);
    }

    if (target->state().close_requested)
    {
        return rendered::success(frame_result::surface_closed);
    }

    if (extent.width == 0 || extent.height == 0 || target->state().minimized)
    {
        return rendered::success(frame_result::suspended);
    }

    const auto index = swapchain->GetCurrentBackBufferIndex();
    const auto visible = resume_if_visible();
    if (const auto* error = visible.error_if())
    {
        return rendered::failure(*error);
    }

    if (!*visible.value_if())
    {
        return rendered::success(frame_result::occluded);
    }

    auto& slot = frames[index];
    if (!context->try_wait(slot.fence).has_value())
    {
        return rendered::failure(resource_errc::backend_failed);
    }

    slot.source_owner.reset();
    if (FAILED(slot.allocator->Reset()))
    {
        return rendered::failure(resource_errc::backend_failed);
    }

    if (FAILED(commands->Reset(slot.allocator.Get(), context->pipeline.Get())))
    {
        return rendered::failure(resource_errc::backend_failed);
    }

    transition(slot.buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto output = rtv(index);
    commands->OMSetRenderTargets(1, &output, FALSE, nullptr);
    commands->ClearRenderTargetView(output, frame.clear_color.data(), 0, nullptr);
    if (frame.draw_triangle)
    {
        const D3D12_VIEWPORT viewport{
            0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1};
        const D3D12_RECT scissor{0, 0, static_cast<LONG>(extent.width),
                                 static_cast<LONG>(extent.height)};
        commands->RSSetViewports(1, &viewport);
        commands->RSSetScissorRects(1, &scissor);
        commands->SetGraphicsRootSignature(context->root.Get());
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, 1, 0, 0);
    }

    transition(slot.buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    const auto executed = execute(slot);
    if (const auto* error = executed.error_if())
    {
        return rendered::failure(*error);
    }

    last_index = index;
    has_frame = true;
    ++frame_count;
    const auto result = present_native(false);
    if (FAILED(result))
    {
        return rendered::failure(context->health().lost() ? resource_errc::device_lost
                                                          : resource_errc::backend_failed);
    }

    occluded = result == DXGI_STATUS_OCCLUDED;
    return rendered::success(occluded ? frame_result::occluded : frame_result::presented);
}

/// @brief Only execute a list when it can be retained through an ordinary queue fence.
result<void, resource_errc> native_surface::execute(frame_slot& slot)
{
    using completion = result<void, resource_errc>; ///< Protected queue operation.
    if (FAILED(commands->Close()))
    {
        return completion::failure(resource_errc::backend_failed);
    }

    if (context->next_fence >= UINT64_MAX - 1)
    {
        return completion::failure(resource_errc::timeline_exhausted);
    }

    ID3D12CommandList* lists[]{commands.Get()};
    context->queue->ExecuteCommandLists(1, lists);
    const auto issued = context->try_signal();
    if (!issued.has_value())
    {
        context->drain_noexcept();
        return completion::failure(context->health().lost() ? resource_errc::device_lost
                                                            : resource_errc::backend_failed);
    }

    slot.fence = *issued.value_if();
    return completion::success();
}

/// @brief Observe native frame counters after the caller verifies ownership.
std::uint64_t native_surface::submitted() const
{
    return frame_count;
}
} // namespace atlas::renderer::detail
