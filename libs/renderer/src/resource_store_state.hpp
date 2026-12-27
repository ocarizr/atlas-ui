/** @file @brief Fixed-capacity generational registries and lifetime accounting. */
#pragma once
#include "resource_backend.hpp"
#include "surface_backend.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <limits>
#include <type_traits>

namespace atlas::renderer
{
/// @brief One fixed slot remains occupied until GPU and descriptor references retire.
struct resource_entry
{
    std::shared_ptr<detail::gpu_resource> allocation; ///< Native owner, null only in a free slot.
    std::uint64_t generation = 1;                     ///< Exhausted generations are never reused.
    std::uint64_t charge = 0;                         ///< Native aligned allocation size.
    std::uint64_t last_use = 0;                       ///< Latest protecting fence.
    std::uint64_t initialization =
        0;                   ///< Latest initialization fence; later reads do not undo readiness.
    std::size_t payload = 0; ///< Required full-upload byte count.
    std::uint32_t views = 0; ///< Descriptor slots retaining this texture.
    resource_state state = resource_state::copy_destination; ///< Scheduled state.
    bool texture = false;     ///< Distinguishes buffer and texture handles.
    bool live = false;        ///< Admission-visible lifetime.
    bool initialized = false; ///< A full upload or stored attachment pass has been submitted.
    texture_description description{}; ///< Texture extent and attachment role.
};

/// @brief SRV identity retains its parent slot until the descriptor's last GPU use completes.
struct descriptor_entry
{
    std::uint64_t generation = 1; ///< Slot identity.
    std::uint64_t last_use = 0;   ///< Fence protecting descriptor reuse.
    std::uint32_t resource = 0;   ///< Stable parent slot while occupied.
    bool occupied = false;        ///< Native descriptor slot is reserved.
    bool live = false;            ///< Public descriptor handle is valid.
};

/// @brief Validate provenance before indexing and never resolve stale generations.
template <class Entry, class Tag>
Entry* live_slot(std::pmr::vector<Entry>& slots, std::uint64_t identity,
                 resource_handle<Tag> handle) noexcept
{
    if (handle.owner != identity || handle.index >= slots.size())
    {
        return nullptr;
    }

    auto& slot = slots[handle.index];
    if constexpr (std::is_same_v<Entry, resource_entry>)
    {
        if (slot.texture != std::is_same_v<Tag, texture_tag>)
        {
            return nullptr;
        }
    }

    return slot.live && slot.generation == handle.generation ? &slot : nullptr;
}

/// @brief Store state is exclusively owned by the device coordinator.
class resource_store::impl
{
  public:
    /// @brief Reserve fixed registry capacity and retain the selected device, allocator and
    /// diagnostics.
    impl(std::shared_ptr<detail::device_backend> graphics,
         std::shared_ptr<detail::resource_backend> selected, resource_limits budgets,
         diagnostics::services output)
        : device(std::move(graphics)), backend(std::move(selected)), limits(budgets),
          destinations(std::move(output)), entries(backend->memory()),
          descriptors(backend->memory())
    {
        entries.resize(limits.max_resources);
        descriptors.resize(limits.max_descriptors);
    }

    ~impl()
    {
        diagnostics::operation_measurement scope{destinations,
                                                 {"resource_store.shutdown", "renderer.cpu_wait"}};
        backend->drain();
        diagnostics::write(destinations, diagnostics::log_level::info, "renderer.resources",
                           "GPU resource store drained");
    } ///< Drain before member destruction releases any allocation.

    /// @brief Test thread ownership before inspecting mutable transaction state.
    result<void, resource_errc> access() const noexcept
    {
        using status = result<void, resource_errc>; ///< Coordinator operation status.
        if (!device->owns_thread())
        {
            return status::failure(resource_errc::wrong_thread);
        }

        if (submitting)
        {
            return status::failure(resource_errc::recording);
        }

        return status::success();
    }

    /// @brief Check provenance before observing any device progress.
    bool accepts(completion_token value) const
    {
        return (value.owner == 0 && value.value == 0) ||
               (value.owner == device->identity && value.value != 0 &&
                value.value <= backend->issued());
    }

    /// @brief Preflight all payloads before one native submission.
    resource_result<completion_token> upload(std::span<const resource_upload> requests,
                                             std::stop_token cancellation);

    /// @brief Reserve a shader descriptor for an already validated parent.
    resource_result<descriptor_handle> allocate_view(resource_entry& parent,
                                                     std::uint32_t texture_index);

    /// @brief Allocate native storage only after verifying both registry and byte capacity.
    template <class Tag, class Description>
    resource_result<resource_handle<Tag>> allocate(Description description);

    /// @brief Reject unknown state values before testing a resource role.
    static bool supported(resource_state target) noexcept
    {
        return target == resource_state::copy_source ||
               target == resource_state::copy_destination ||
               target == resource_state::shader_read || target == resource_state::render_target ||
               target == resource_state::depth_write;
    }

    /// @brief Buffers and sampled, color and depth textures have distinct state sets.
    static bool compatible(const resource_entry& entry, resource_state target) noexcept
    {
        switch (target)
        {
            case resource_state::render_target:
                return entry.texture && entry.description.role == texture_role::color_target;
            case resource_state::depth_write:
                return entry.texture && entry.description.role == texture_role::depth_target;
            case resource_state::shader_read:
                return !entry.texture || entry.description.role != texture_role::depth_target;
            default:
                return true;
        }
    }

    /// @brief Reclaim completed transfers and retired slots under checked coordinator access.
    collection_result collect(completion_token token);

    bool submitting = false; ///< Coordinator-only transaction guard across joined recording.
    std::shared_ptr<detail::device_backend> device;    ///< Pins queue provenance and native owner.
    std::shared_ptr<detail::resource_backend> backend; ///< Destroyed after registry entries.
    resource_limits limits;                            ///< Fixed capacities and charged byte quota.
    diagnostics::services destinations;                ///< Retained library diagnostics.
    std::uint64_t identity = detail::next_identity();  ///< Store-local handle provenance.
    mutable std::pmr::vector<resource_entry>
        entries; ///< Fixed slots, stable while descriptors reference parents.
    mutable std::pmr::vector<descriptor_entry> descriptors; ///< Fixed SRV slots.
    std::uint64_t allocation_bytes = 0; ///< Includes retired GPU allocation ranges.
};
} // namespace atlas::renderer
