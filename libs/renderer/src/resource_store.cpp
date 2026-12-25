/** @file @brief Public resource operations and bounded fence-based reclamation. */
#include "resource_admission.hpp"
#include "resource_store_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::renderer
{
/// @brief Preserve the legacy default without exposing native format identifiers.
texture_format texture_description::resolved_format() const noexcept
{
    if (format != texture_format::automatic)
    {
        return format;
    }

    return role == texture_role::depth_target ? texture_format::d32_float
                                              : texture_format::rgba8_unorm;
}

/// @brief Calculate tight storage for the validated chain with no native padding.
resource_result<std::size_t> texture_description::try_payload_size() const noexcept
{
    if (!valid())
    {
        return resource_result<std::size_t>::failure(resource_errc::invalid_description);
    }

    std::size_t texels = 0;
    for (std::uint16_t level = 0; level < mip_levels; ++level)
    {
        texels +=
            static_cast<std::size_t>(std::max(1U, width >> level)) * std::max(1U, height >> level);
    }

    return resource_result<std::size_t>::success(
        texels * (resolved_format() == texture_format::r8_unorm ? 1U : 4U));
}

/// @brief Require usable limits that fit the fixed descriptor and transfer registries.
bool resource_limits::valid() const noexcept
{
    return max_resources > 0 && max_resources <= 65536 && max_descriptors > 0 &&
           max_descriptors <= 65536 && max_transfers > 0 && max_transfers <= 4096 &&
           max_allocation_bytes > 0 && max_staging_bytes > 0;
}

/// @brief Failed admission retains an explicit reason and no registry or native resources.
resource_result<void> resource_store::initialization() const noexcept
{
    return impl_ ? resource_result<void>::success() : resource_result<void>::failure(failure_);
}

/// @brief Initialize bounded GPU ownership on the existing device coordinator.
resource_store::resource_store(device& graphics, resource_limits limits)
{
    diagnostics::operation_measurement scope{graphics.diagnostics_,
                                             {"resource_store.initialize", "renderer.cpu"}};
    if (!graphics.backend_)
    {
        scope.fail();
        return;
    }

    if (!graphics.backend_->owns_thread())
    {
        failure_ = resource_errc::wrong_thread;
        scope.fail();
        return;
    }

    if (!limits.valid())
    {
        failure_ = resource_errc::invalid_description;
        scope.fail();
        return;
    }

    auto selected = detail::make_resource_backend(graphics.backend_, limits);
    if (!selected)
    {
        scope.fail();
        return;
    }

    impl_ = std::make_shared<impl>(graphics.backend_, std::move(selected), limits,
                                   graphics.diagnostics_);
    if (!impl_->identity)
    {
        impl_.reset();
        scope.fail();
        return;
    }

    diagnostics::write(impl_->destinations, diagnostics::log_level::info, "renderer.resources",
                       "GPU resource store initialized");
}

/// @brief Drain retained GPU work before releasing native ownership on the coordinator.
resource_store::~resource_store() = default;

/// @brief Return the live scheduled state without touching a rejected texture.
result<resource_state, resource_errc> resource_store::try_state(texture_handle value) const noexcept
{
    using state_result = result<resource_state, resource_errc>; ///< Validated texture state.
    const auto access = impl_ ? impl_->access() : initialization();
    if (const auto* error = access.error_if())
    {
        return state_result::failure(*error);
    }

    const auto* entry = live_slot(impl_->entries, impl_->identity, value);
    if (!entry)
    {
        return state_result::failure(resource_errc::invalid_handle);
    }

    return state_result::success(entry->state);
}

namespace
{
/// @brief Reject stale handles and foreign completion tokens before retiring a live slot.
template <class Registry, class Tag>
resource_result<void> protect(Registry& registry, resource_handle<Tag> handle,
                              completion_token after) noexcept
{
    auto access = registry.access();
    if (!access.has_value())
    {
        return access;
    }

    auto* entry = live_slot(registry.entries, registry.identity, handle);
    if (!entry)
    {
        return resource_result<void>::failure(resource_errc::invalid_handle);
    }

    if (!registry.accepts(after))
    {
        return resource_result<void>::failure(resource_errc::invalid_token);
    }

    entry->last_use = std::max(entry->last_use, after.value);
    return resource_result<void>::success();
}
} // namespace

/// @brief Pin a live buffer through a verified queue point.
resource_result<void> resource_store::try_mark_used(buffer_handle handle,
                                                    completion_token after) noexcept
{
    if (!impl_)
    {
        return initialization();
    }

    return protect(*impl_, handle, after);
}

/// @brief Pin a live texture through a verified queue point.
resource_result<void> resource_store::try_mark_used(texture_handle handle,
                                                    completion_token after) noexcept
{
    if (!impl_)
    {
        return initialization();
    }

    return protect(*impl_, handle, after);
}

/// @brief Retire a buffer while preserving its protecting fence.
resource_result<void> resource_store::try_release(buffer_handle value,
                                                  completion_token after) noexcept
{
    auto protected_use = try_mark_used(value, after);
    if (protected_use.has_value())
    {
        impl_->entries[value.index].live = false;
    }

    return protected_use;
}

/// @brief Retire a texture while preserving its protecting fence and retained views.
resource_result<void> resource_store::try_release(texture_handle value,
                                                  completion_token after) noexcept
{
    auto protected_use = try_mark_used(value, after);
    if (protected_use.has_value())
    {
        impl_->entries[value.index].live = false;
    }

    return protected_use;
}

/// @brief Avoid native progress queries when called from a reentrant coordinator callback.
result<void, resource_errc> resource_store::try_collect() noexcept
{
    using status = result<void, resource_errc>; ///< Coordinator operation status.
    auto access = impl_ ? impl_->access() : initialization();
    if (!access.has_value())
    {
        return access;
    }

    const auto collected = try_collect({});
    if (!collected.has_value())
    {
        return status::failure(resource_errc::backend_failed);
    }

    return status::success();
}

/// @brief Reject access before observing progress or reclaiming a resource.
collection_result resource_store::try_collect(completion_token token) noexcept
{
    const auto access = impl_ ? impl_->access() : initialization();
    if (!impl_)
    {
        return collection_result::failure(collection_errc::backend_failed);
    }

    if (const auto* error = access.error_if())
    {
        return collection_result::failure(*error == resource_errc::wrong_thread
                                              ? collection_errc::wrong_thread
                                              : collection_errc::recording);
    }

    return impl_->collect(token);
}

/// @brief Use one observed GPU watermark for staging, descriptor and parent retirement.
collection_result resource_store::impl::collect(completion_token token)
{
    if (!accepts(token))
    {
        return collection_result::failure(collection_errc::invalid_token);
    }

    diagnostics::operation_measurement scope{destinations, {"resource.collect", "renderer.cpu"}};
    const auto observed = backend->completed();
    if (!observed.has_value())
    {
        scope.fail();
        return collection_result::failure(collection_errc::backend_failed);
    }

    const auto complete = *observed.value_if();
    if (complete < token.value)
    {
        scope.fail();
        return collection_result::failure(collection_errc::pending);
    }

    backend->collect(complete);
    for (auto& view : descriptors)
    {
        if (view.occupied && !view.live && view.last_use <= complete)
        {
            --entries[view.resource].views;
            const auto generation = view.generation + 1;
            view = {};
            view.generation = generation;
        }
    }

    for (auto& entry : entries)
    {
        if (entry.allocation && !entry.live && entry.views == 0 && entry.last_use <= complete)
        {
            allocation_bytes -= entry.charge;
            const auto generation = entry.generation + 1;
            entry = {};
            entry.generation = generation;
        }
    }

    return collection_result::success();
}

/// @brief Report occupied allocation ranges and staging separately from allocator heap reservation.
resource_result<resource_statistics> resource_store::try_statistics() const noexcept
{
    using observation = resource_result<resource_statistics>; ///< Occupancy or access failure.
    const auto access = impl_ ? impl_->access() : initialization();
    if (const auto* error = access.error_if())
    {
        return observation::failure(*error);
    }

    auto result = impl_->backend->statistics();
    result.allocation_bytes = impl_->allocation_bytes;
    for (const auto& entry : impl_->entries)
    {
        result.live_resources += static_cast<std::size_t>(entry.live);
        result.retired_resources += static_cast<std::size_t>(entry.allocation && !entry.live);
    }

    for (const auto& view : impl_->descriptors)
    {
        result.live_descriptors += static_cast<std::size_t>(view.live);
        result.retired_descriptors += static_cast<std::size_t>(view.occupied && !view.live);
    }

    return observation::success(result);
}
} // namespace atlas::renderer
