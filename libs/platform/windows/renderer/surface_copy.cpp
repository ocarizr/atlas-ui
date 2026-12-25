/** @file @brief Copy generic pass output to a swapchain without CPU readback. */
#include "native_renderer.hpp"
#include "native_resources.hpp"

namespace atlas::renderer::detail
{
/// @brief Copy a same-device, same-extent RGBA source while preserving its scheduled state.
resource_result<surface_copy_result>
native_surface::present(const std::shared_ptr<gpu_resource>& source, resource_state state,
                        std::shared_ptr<void> owner, std::uint64_t device_identity)
{
    using copy =
        resource_result<surface_copy_result>; ///< Checked native submission and queue fence.
    if (!context->owns_thread())
    {
        return copy::failure(resource_errc::wrong_thread);
    }

    if (context->health().lost())
    {
        return copy::failure(resource_errc::device_lost);
    }

    if (context->identity != device_identity)
    {
        return copy::failure(resource_errc::invalid_handle);
    }

    if (target->state().close_requested)
    {
        return copy::success(surface_copy_result{frame_result::surface_closed});
    }

    if (extent.width == 0 || extent.height == 0 || target->state().minimized)
    {
        return copy::success(surface_copy_result{frame_result::suspended});
    }

    const auto native = std::static_pointer_cast<native_resource>(source);
    if (native->description.Width != extent.width || native->description.Height != extent.height)
    {
        return copy::failure(resource_errc::invalid_description);
    }

    const auto index = swapchain->GetCurrentBackBufferIndex();
    const auto visible = resume_if_visible();
    if (const auto* error = visible.error_if())
    {
        return copy::failure(*error);
    }

    if (!*visible.value_if())
    {
        return copy::success(surface_copy_result{frame_result::occluded, 0});
    }

    auto& slot = frames[index];
    if (!context->try_wait(slot.fence).has_value())
    {
        return copy::failure(resource_errc::backend_failed);
    }

    slot.source_owner.reset();
    if (FAILED(slot.allocator->Reset()))
    {
        return copy::failure(resource_errc::backend_failed);
    }

    if (FAILED(commands->Reset(slot.allocator.Get(), nullptr)))
    {
        return copy::failure(resource_errc::backend_failed);
    }

    const auto before = native_state(state, true);
    barrier(*commands.Get(), native->get(), before, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(*commands.Get(), slot.buffer.Get(), D3D12_RESOURCE_STATE_PRESENT,
            D3D12_RESOURCE_STATE_COPY_DEST);
    commands->CopyResource(slot.buffer.Get(), native->get());
    barrier(*commands.Get(), native->get(), D3D12_RESOURCE_STATE_COPY_SOURCE, before);
    barrier(*commands.Get(), slot.buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_PRESENT);
    const auto executed = execute(slot);
    if (const auto* error = executed.error_if())
    {
        return copy::failure(*error);
    }

    slot.source_owner = std::move(owner);
    last_index = index;
    has_frame = true;
    ++frame_count;
    const auto result = present_native(false);
    // A failed Present must not let the caller release a source still used by the queue.
    if (FAILED(result))
    {
        context->drain_noexcept();
        return copy::failure(context->health().lost() ? resource_errc::device_lost
                                                      : resource_errc::backend_failed);
    }

    occluded = result == DXGI_STATUS_OCCLUDED;
    return copy::success(surface_copy_result{
        occluded ? frame_result::occluded : frame_result::presented, slot.fence});
}
} // namespace atlas::renderer::detail
