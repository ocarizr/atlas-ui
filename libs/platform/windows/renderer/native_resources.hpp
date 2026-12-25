/** @file @brief Native GPU allocations and retained transfer batches. */
#pragma once
#include "native_device.hpp"
#include "resource_backend.hpp"

namespace atlas::renderer::detail
{
DXGI_FORMAT native_format(texture_format format); ///< Map an explicit storage/view format.

/// @brief Single owner of both the resource and its D3D12MA placement range.
class native_resource final : public gpu_resource
{
  public:
    com_ptr<D3D12MA::Allocation> allocation; ///< Owns the resource without a second COM reference.
    D3D12_RESOURCE_DESC description{};       ///< Native copy/allocation description.

    ID3D12Resource* get() const
    {
        return allocation->GetResource();
    } ///< Borrow allocation-owned object.
};

/// @brief All command resources remain alive until the protecting queue fence completes.
struct transfer_batch
{
    explicit transfer_batch(std::pmr::memory_resource* memory) : destinations(memory)
    {
    } ///< Retain batch destinations in the device PMR domain.

    com_ptr<ID3D12CommandAllocator> allocator;   ///< Exclusive recording allocator.
    com_ptr<ID3D12GraphicsCommandList> commands; ///< Recorded transfer commands.
    std::shared_ptr<gpu_resource> destination;   ///< Retained destination allocation.
    std::pmr::vector<std::shared_ptr<gpu_resource>> destinations; ///< Batch upload lifetimes.
    std::uint64_t fence = 0;  ///< Protects every object in this batch.
    std::uint64_t bytes = 0;  ///< Charged upload footprint bytes.
    std::uint64_t offset = 0; ///< Start of the protected contiguous ring range.
};

/// @brief Bounded upload queue and shader-visible descriptor heap on the device coordinator.
class native_resources final : public resource_backend
{
  public:
    bool initialize(); ///< Create the shader descriptor heap.
    /// @brief Retain the device and reserve bounded transfer metadata.
    native_resources(std::shared_ptr<native_device> device, resource_limits limits);

    /// @brief Drain retained GPU work before releasing native ownership on the coordinator.
    ~native_resources() override
    {
        drain();
    }

    /// @brief Query the native aligned allocation requirement used for byte admission.
    std::uint64_t requirements(buffer_description description) const override;
    /// @brief Query the native aligned allocation requirement used for byte admission.
    std::uint64_t requirements(texture_description description) const override;
    /// @brief Allocate only after slot and aligned-byte admission checks have succeeded.
    std::shared_ptr<gpu_resource> create(buffer_description description) override;
    /// @brief Allocate only after slot and aligned-byte admission checks have succeeded.
    std::shared_ptr<gpu_resource> create(texture_description description) override;
    /// @brief Write the texture SRV into a previously reserved native descriptor slot.
    bool view(const std::shared_ptr<gpu_resource>& resource, std::uint32_t index) override;
    /// @brief Copy exact source bytes into retained staging and publish the protecting queue fence.
    resource_result<std::uint64_t> upload(std::span<const gpu_upload> requests,
                                          std::stop_token cancellation) override;

    /// @brief Adapt native diagnostic studies to the same single-entry batch path.
    resource_result<std::uint64_t> upload(const std::shared_ptr<gpu_resource>& resource,
                                          resource_state before, std::span<const std::byte> bytes)
    {
        const gpu_upload request{resource, before, bytes};
        return upload(std::span{&request, 1}, {});
    }

    /// @brief Schedule an explicit native state change and extend the resource lifetime.
    resource_result<std::uint64_t> transition(const std::shared_ptr<gpu_resource>& resource,
                                              resource_state before, resource_state after) override;
    /// @brief Copy initialized GPU data to CPU bytes and restore the scheduled resource state.
    resource_result<std::vector<std::byte>> readback(const std::shared_ptr<gpu_resource>& resource,
                                                     resource_state before,
                                                     std::uint16_t mip) override;
    /// @brief Observe queue completion and reject device-removal sentinels.
    resource_result<std::uint64_t> completed() const override;

    /// @brief Observe the latest value issued on the one device queue timeline.
    std::uint64_t issued() const override
    {
        return context->next_fence;
    }

    /// @brief Wait only on the coordinator with the device diagnostic timeout.
    resource_result<void> wait(std::uint64_t value) override
    {
        const auto waited = context->try_wait(value);
        if (!waited.has_value())
        {
            return resource_result<void>::failure(context->health().lost()
                                                      ? resource_errc::device_lost
                                                      : resource_errc::backend_failed);
        }

        return resource_result<void>::success();
    }

    /// @brief Reclaim completed staging and retired slots without blocking for GPU completion.
    void collect(std::uint64_t complete) override;
    /// @brief Report occupied allocation ranges and staging separately from allocator heap
    /// reservation.
    resource_statistics statistics() const override;

    /// @brief Borrow the CPU PMR resource retained by the device.
    std::pmr::memory_resource* memory() const override
    {
        return context->memory.get();
    }

    /// @brief Complete queued GPU use before releasing retained native storage.
    void drain() noexcept override
    {
        context->drain_noexcept();
    }

    /// @brief Reclaim only if a real queue watermark was observed.
    resource_result<void> refresh()
    {
        const auto done = completed();
        if (const auto* error = done.error_if())
        {
            return resource_result<void>::failure(*error);
        }

        collect(*done.value_if());
        return resource_result<void>::success();
    }

    resource_result<void>
    begin(transfer_batch& batch, const std::shared_ptr<gpu_resource>& destination,
          std::uint64_t upload_bytes = 0); ///< Admit a bounded transfer batch.
    resource_result<std::uint64_t>
    submit(transfer_batch batch); ///< Signal and retain with no post-execute allocation.
    com_ptr<D3D12MA::Allocation>
    allocate(const D3D12_RESOURCE_DESC& description, D3D12_HEAP_TYPE heap,
             D3D12_RESOURCE_STATES state) const; ///< Allocate through D3D12MA.
    std::shared_ptr<native_device> context;      ///< Queue and allocator lifetime.
    resource_limits limits;                      ///< Immutable capacity/budget policy.
    com_ptr<ID3D12DescriptorHeap> descriptors;   ///< One bounded shader-visible SRV heap.
    std::pmr::vector<transfer_batch> pending;    ///< Capacity reserved before any submission.
    std::pmr::vector<transfer_batch>
        reusable;                    ///< Completed allocators/lists, reset only after their fence.
    std::uint64_t staging_bytes = 0; ///< In-flight logical upload footprint bytes.
    com_ptr<D3D12MA::Allocation> upload_ring; ///< Lazily allocated fixed-capacity upload storage.
    std::uint64_t upload_cursor = 0;      ///< Next candidate byte; wraps only into a free range.
    std::uint64_t upload_submissions = 0; ///< Accepted upload batch count.
};

D3D12_RESOURCE_DESC buffer_desc(std::uint64_t size); ///< Describe a byte-addressed buffer.
D3D12_RESOURCE_DESC texture_desc(texture_description description); ///< Describe typed mip storage.
D3D12_RESOURCE_STATES native_state(resource_state state,
                                   bool texture); ///< Translate portable scheduled states.
void barrier(ID3D12GraphicsCommandList& commands, ID3D12Resource* resource,
             D3D12_RESOURCE_STATES before,
             D3D12_RESOURCE_STATES after); ///< Skip redundant whole-resource barriers.
} // namespace atlas::renderer::detail
