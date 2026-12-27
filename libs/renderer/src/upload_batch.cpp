/** @file @brief Validate complete upload batches before publishing any resource state. */
#include "resource_store_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::renderer
{
/// @brief Preserve unsent resource state if any admission check fails.
resource_result<completion_token>
resource_store::impl::upload(std::span<const resource_upload> requests,
                             std::stop_token cancellation)
{
    using outcome = resource_result<completion_token>; ///< One shared upload fence.
    diagnostics::operation_measurement scope{destinations, {"resource.upload", "renderer.cpu"}};
    if (requests.empty() || requests.size() > limits.max_resources)
    {
        scope.fail();
        return outcome::failure(resource_errc::invalid_batch_size);
    }

    if (cancellation.stop_requested())
    {
        scope.fail();
        return outcome::failure(resource_errc::cancelled);
    }

    std::pmr::vector<detail::gpu_upload> resolved{backend->memory()};
    std::pmr::vector<resource_entry*> targets{backend->memory()};
    resolved.reserve(requests.size());
    targets.reserve(requests.size());
    for (const auto& request : requests)
    {
        auto* slot = std::visit(
            [&](auto handle)
            {
                return live_slot(entries, identity, handle);
            },
            request.destination);
        if (!slot)
        {
            scope.fail();
            return outcome::failure(resource_errc::invalid_handle);
        }

        const auto& entry = *slot;
        if (request.bytes.size() != entry.payload)
        {
            scope.fail();
            return outcome::failure(resource_errc::invalid_payload);
        }

        if (entry.texture && entry.description.role == texture_role::depth_target)
        {
            scope.fail();
            return outcome::failure(resource_errc::invalid_role);
        }

        if (std::find(targets.begin(), targets.end(), &entry) != targets.end())
        {
            scope.fail();
            return outcome::failure(resource_errc::duplicate_target);
        }

        targets.push_back(slot);
        resolved.push_back({entry.allocation, entry.state, request.bytes});
    }

    const auto uploaded = backend->upload(resolved, std::move(cancellation));
    if (const auto* error = uploaded.error_if())
    {
        scope.fail();
        return outcome::failure(*error);
    }

    const auto fence = *uploaded.value_if();
    for (auto* entry : targets)
    {
        entry->last_use = fence;
        entry->initialized = true;
        entry->initialization = fence;
        entry->state = resource_state::shader_read;
    }

    return outcome::success(completion_token{device->identity, fence});
}

} // namespace atlas::renderer
