/** @file @brief Checked resource operations for render coordinators. */
#include "resource_admission.hpp"

namespace atlas::renderer
{
namespace
{
/// @brief Verify resource ownership and dimensions before touching a fixed registry slot.
template <class Tag, class Registry, class Description>
resource_result<resource_handle<Tag>> admit(Registry& registry, Description description) noexcept
{
    using outcome =
        resource_result<resource_handle<Tag>>; ///< Admitted registry slot or rejected allocation.
    const auto access = registry.access();
    if (const auto* error = access.error_if())
    {
        return outcome::failure(*error);
    }

    if (!description.valid())
    {
        return outcome::failure(resource_errc::invalid_description);
    }

    return registry.template allocate<Tag>(description);
}

using bytes_result = resource_result<std::vector<std::byte>>; ///< CPU-owned readback data.

/// @brief Reject absent subresources and unreadable allocations before staging.
template <class Registry, class Handle>
bytes_result copy_bytes(Registry& registry, Handle handle, std::uint16_t mip) noexcept
{
    const auto access = registry.access();
    if (const auto* error = access.error_if())
    {
        return bytes_result::failure(*error);
    }

    const auto* entry = live_slot(registry.entries, registry.identity, handle);
    if (!entry)
    {
        return bytes_result::failure(resource_errc::invalid_handle);
    }

    if (mip >= entry->description.mip_levels)
    {
        return bytes_result::failure(resource_errc::invalid_mip);
    }

    if (!entry->initialized)
    {
        return bytes_result::failure(resource_errc::uninitialized);
    }

    diagnostics::operation_measurement scope{registry.destinations,
                                             {"resource.readback", "renderer.cpu_wait"}};
    auto measured = registry.backend->readback(entry->allocation, entry->state, mip);
    if (!measured.has_value())
    {
        scope.fail();
    }

    return measured;
}
} // namespace

/// @brief Construct the store only after checking limits and device thread ownership.
resource_result<std::unique_ptr<resource_store>>
resource_store::try_create(device& graphics, resource_limits limits) noexcept
{
    using outcome =
        resource_result<std::unique_ptr<resource_store>>; ///< Fully initialized registry.
    auto created = std::make_unique<resource_store>(graphics, limits);
    if (!created->impl_)
    {
        return outcome::failure(created->failure_);
    }

    return outcome::success(std::move(created));
}

/// @brief Admit a buffer using the same fixed-slot allocator as native submissions.
resource_result<buffer_handle>
resource_store::try_create_buffer(buffer_description description) noexcept
{
    if (!impl_)
    {
        return resource_result<buffer_handle>::failure(failure_);
    }

    return admit<buffer_tag>(*impl_, description);
}

/// @brief Admit a texture and its aligned allocation charge.
resource_result<texture_handle>
resource_store::try_create_texture(texture_description description) noexcept
{
    if (!impl_)
    {
        return resource_result<texture_handle>::failure(failure_);
    }

    return admit<texture_tag>(*impl_, description);
}

/// @brief Validate sampling compatibility before reserving a descriptor.
resource_result<descriptor_handle> resource_store::try_create_view(texture_handle texture) noexcept
{
    using outcome = resource_result<descriptor_handle>; ///< Published shader view.
    const auto state = try_state(texture);
    if (const auto* error = state.error_if())
    {
        return outcome::failure(*error);
    }

    auto& parent = impl_->entries[texture.index];
    if (parent.description.role == texture_role::depth_target)
    {
        return outcome::failure(resource_errc::invalid_description);
    }

    return impl_->allocate_view(parent, texture.index);
}

/// @brief Submit the same atomic transaction for one buffer.
resource_result<completion_token>
resource_store::try_upload(buffer_handle target, std::span<const std::byte> bytes) noexcept
{
    const resource_upload request{target, bytes};
    return try_upload(std::span{&request, 1});
}

/// @brief Submit the same atomic transaction for one texture.
resource_result<completion_token>
resource_store::try_upload(texture_handle target, std::span<const std::byte> bytes) noexcept
{
    const resource_upload request{target, bytes};
    return try_upload(std::span{&request, 1});
}

/// @brief Preserve cancellation and validation outcomes across native batch dispatch.
resource_result<completion_token>
resource_store::try_upload(std::span<const resource_upload> requests,
                           std::stop_token cancellation) noexcept
{
    using outcome = resource_result<completion_token>; ///< One shared upload fence.
    const auto access = impl_ ? impl_->access() : initialization();
    if (const auto* error = access.error_if())
    {
        return outcome::failure(*error);
    }

    return impl_->upload(requests, std::move(cancellation));
}

/// @brief Admit a wait only on this device and collect completed lifetimes.
resource_result<void> resource_store::try_wait(completion_token token) noexcept
{
    using status = resource_result<void>; ///< Coordinator operation status.
    auto access = impl_ ? impl_->access() : initialization();
    if (!access.has_value())
    {
        return access;
    }

    if (!impl_->accepts(token))
    {
        return status::failure(resource_errc::invalid_token);
    }

    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"resource.wait", "renderer.cpu_wait"}};
    auto waited = impl_->backend->wait(token.value);
    if (!waited.has_value())
    {
        scope.fail();
        return waited;
    }

    auto measured = try_collect();
    if (!measured.has_value())
    {
        scope.fail();
    }

    return measured;
}

namespace
{
/// @brief Validate resource identity and observe a terminal device fault independently.
template <class Registry, class Handle>
resource_result<bool> observe_ready(const Registry& registry, Handle handle) noexcept
{
    const auto access = registry.access();
    if (const auto* error = access.error_if())
    {
        return resource_result<bool>::failure(*error);
    }

    const auto* entry = live_slot(registry.entries, registry.identity, handle);
    if (!entry)
    {
        return resource_result<bool>::failure(resource_errc::invalid_handle);
    }

    if (registry.device->health().lost())
    {
        return resource_result<bool>::failure(resource_errc::device_lost);
    }

    const auto completed = registry.backend->completed();
    if (const auto* error = completed.error_if())
    {
        return resource_result<bool>::failure(*error);
    }

    return resource_result<bool>::success(entry->initialized &&
                                          *completed.value_if() >= entry->initialization);
}

/// @brief Validate a scheduled state before asking the GPU to record a transition.
template <class Registry, class Handle>
resource_result<completion_token> move_to(Registry& registry, Handle handle,
                                          resource_state target) noexcept
{
    const auto access = registry.access();
    if (const auto* error = access.error_if())
    {
        return resource_result<completion_token>::failure(*error);
    }

    auto* entry = live_slot(registry.entries, registry.identity, handle);
    if (!entry)
    {
        return resource_result<completion_token>::failure(resource_errc::invalid_handle);
    }

    if (!Registry::supported(target) || !Registry::compatible(*entry, target))
    {
        return resource_result<completion_token>::failure(resource_errc::invalid_role);
    }

    diagnostics::operation_measurement scope{registry.destinations,
                                             {"resource.transition", "renderer.cpu"}};
    const auto fence = registry.backend->transition(entry->allocation, entry->state, target);
    if (const auto* error = fence.error_if())
    {
        scope.fail();
        return resource_result<completion_token>::failure(*error);
    }

    entry->last_use = *fence.value_if();
    entry->state = target;
    return resource_result<completion_token>::success(
        completion_token{registry.device->identity, *fence.value_if()});
}
} // namespace

/// @brief Reject unavailable buffers before reporting their scheduled state.
resource_result<resource_state> resource_store::try_state(buffer_handle buffer) const noexcept
{
    const auto access = impl_ ? impl_->access() : initialization();
    if (const auto* error = access.error_if())
    {
        return resource_result<resource_state>::failure(*error);
    }

    const auto* entry = live_slot(impl_->entries, impl_->identity, buffer);
    if (!entry)
    {
        return resource_result<resource_state>::failure(resource_errc::invalid_handle);
    }

    return resource_result<resource_state>::success(entry->state);
}

/// @brief Check initialization and queue completion on a live texture.
resource_result<bool> resource_store::try_ready(texture_handle texture) const noexcept
{
    if (!impl_)
    {
        return resource_result<bool>::failure(failure_);
    }

    return observe_ready(*impl_, texture);
}

/// @brief Check initialization and queue completion on a live buffer.
resource_result<bool> resource_store::try_ready(buffer_handle buffer) const noexcept
{
    if (!impl_)
    {
        return resource_result<bool>::failure(failure_);
    }

    return observe_ready(*impl_, buffer);
}

/// @brief Admit an explicit buffer state change.
resource_result<completion_token> resource_store::try_transition(buffer_handle handle,
                                                                 resource_state target) noexcept
{
    if (!impl_)
    {
        return resource_result<completion_token>::failure(failure_);
    }

    return move_to(*impl_, handle, target);
}

/// @brief Admit an explicit texture state change.
resource_result<completion_token> resource_store::try_transition(texture_handle handle,
                                                                 resource_state target) noexcept
{
    if (!impl_)
    {
        return resource_result<completion_token>::failure(failure_);
    }

    return move_to(*impl_, handle, target);
}

/// @brief Return a checked copy of the initialized buffer.
resource_result<std::vector<std::byte>> resource_store::try_readback(buffer_handle buffer) noexcept
{
    if (!impl_)
    {
        return resource_result<std::vector<std::byte>>::failure(failure_);
    }

    return copy_bytes(*impl_, buffer, 0);
}

/// @brief Return a checked copy of the selected texture mip.
resource_result<std::vector<std::byte>> resource_store::try_readback(texture_handle texture,
                                                                     std::uint16_t mip) noexcept
{
    if (!impl_)
    {
        return resource_result<std::vector<std::byte>>::failure(failure_);
    }

    return copy_bytes(*impl_, texture, mip);
}

/// @brief Validate descriptor identity and queue provenance before advancing a fence.
resource_result<void> resource_store::try_mark_used(descriptor_handle descriptor,
                                                    completion_token after) noexcept
{
    auto access = impl_ ? impl_->access() : initialization();
    if (!access.has_value())
    {
        return access;
    }

    if (!live_slot(impl_->descriptors, impl_->identity, descriptor))
    {
        return resource_result<void>::failure(resource_errc::invalid_handle);
    }

    if (!impl_->accepts(after))
    {
        return resource_result<void>::failure(resource_errc::invalid_token);
    }

    auto& view = impl_->descriptors[descriptor.index];
    view.last_use = std::max(view.last_use, after.value);
    auto& parent = impl_->entries[view.resource];
    parent.last_use = std::max(parent.last_use, after.value);
    return resource_result<void>::success();
}

/// @brief Retire a live descriptor and pin its parent through the last use.
resource_result<void> resource_store::try_release(descriptor_handle descriptor,
                                                  completion_token after) noexcept
{
    auto protected_use = try_mark_used(descriptor, after);
    if (!protected_use.has_value())
    {
        return protected_use;
    }

    auto& view = impl_->descriptors[descriptor.index];
    view.last_use = std::max(view.last_use, impl_->entries[view.resource].last_use);
    view.live = false;
    return resource_result<void>::success();
}

/// @brief Report issued queue progress only for tokens from this device.
resource_result<bool> resource_store::try_completed(completion_token token) const noexcept
{
    const auto access = impl_ ? impl_->access() : initialization();
    if (const auto* error = access.error_if())
    {
        return resource_result<bool>::failure(*error);
    }

    if (!impl_->accepts(token))
    {
        return resource_result<bool>::failure(resource_errc::invalid_token);
    }

    const auto progress = impl_->backend->completed();
    if (const auto* error = progress.error_if())
    {
        return resource_result<bool>::failure(*error);
    }

    return resource_result<bool>::success(*progress.value_if() >= token.value);
}
} // namespace atlas::renderer
