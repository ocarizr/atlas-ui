/** @file @brief Validate complete upload batches before publishing any resource state. */
#include "resource_store_state.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::renderer
{
/// @brief Resolve and validate every target before one atomic native batch submission.
completion_token resource_store::upload(std::span<const resource_upload> requests,
                                        std::stop_token cancellation)
{
    impl_->check_access();
    const diagnostics::operation_scope scope{impl_->destinations,
                                             {"resource.upload", "renderer.cpu"}};
    if (requests.empty() || requests.size() > impl_->limits.max_resources)
    {
        throw std::invalid_argument("upload batch must contain one to max_resources targets");
    }

    if (cancellation.stop_requested())
    {
        throw std::runtime_error("GPU upload cancelled");
    }

    std::pmr::vector<detail::gpu_upload> resolved{impl_->backend->memory()};
    std::pmr::vector<resource_entry*> entries{impl_->backend->memory()};
    resolved.reserve(requests.size());
    entries.reserve(requests.size());
    for (const auto& request : requests)
    {
        auto& entry = std::visit(
            [&](auto handle) -> resource_entry&
            {
                return impl_->get(handle);
            },
            request.destination);
        if (request.bytes.size() != entry.payload)
        {
            throw std::invalid_argument("upload must initialize the exact full resource payload");
        }

        if (entry.texture && entry.description.role == texture_role::depth_target)
        {
            throw std::invalid_argument("depth targets are initialized by render passes");
        }

        if (std::find(entries.begin(), entries.end(), &entry) != entries.end())
        {
            throw std::invalid_argument("upload batch contains a duplicate target");
        }

        entries.push_back(&entry);
        resolved.push_back({entry.allocation, entry.state, request.bytes});
    }

    const auto fence = impl_->backend->upload(resolved, std::move(cancellation));
    for (auto* entry : entries)
    {
        entry->last_use = fence;
        entry->initialized = true;
        entry->initialization = fence;
        entry->state = resource_state::shader_read;
    }

    return {impl_->device->identity, fence};
}
} // namespace atlas::renderer
