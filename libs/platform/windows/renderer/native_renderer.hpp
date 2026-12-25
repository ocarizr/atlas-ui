/** @file @brief DXGI presentation state sharing the native graphics queue. */
#pragma once
#include "native_device.hpp"
#include "surface_backend.hpp"

namespace atlas::renderer::detail
{
/// @brief One independently fenced backbuffer allocator.
struct frame_slot
{
    com_ptr<ID3D12CommandAllocator> allocator; ///< Reused only after its fence completes.
    com_ptr<ID3D12Resource> buffer;            ///< Swapchain-owned render target.
    std::uint64_t fence = 0;                   ///< Last submission using this allocator.
    std::shared_ptr<void> source_owner; ///< Pins resource registry until this frame completes.
};

/// @brief Flip-model presentation surface with bounded frame slots.
class native_surface : public surface_backend
{
  public:
    /// @brief Create a flip-model swapchain with individually fenced frame allocators.
    native_surface(std::shared_ptr<native_device> context,
                   std::shared_ptr<window::detail::presentation_backend> target,
                   surface_options options);
    /// @brief Release retained resources on the owner thread after outstanding work completes.
    ~native_surface() override;
    /// @brief Update physical extents, suspending zero-size rendering and draining before buffer
    /// replacement.
    result<void, resource_errc> resize(surface_extent extent) override;
    /// @brief Reuse only completed frame slots, then record, signal and present.
    result<frame_result, resource_errc> render(const frame_description& frame) override;
    result<surface_copy_result, resource_errc>
    present(const std::shared_ptr<gpu_resource>& source, resource_state state,
            std::shared_ptr<void> owner,
            std::uint64_t device_identity) override; ///< Copy a rendered target to the backbuffer.
    /// @brief Synchronize and return tightly packed CPU bytes from the last rendered frame.
    result<frame_image, resource_errc> readback() override;

    /// @brief Reject access outside the single graphics coordinator thread.
    std::uint64_t submitted() const override;

    bool owns_thread() const noexcept override
    {
        return context->owns_thread();
    } ///< Observe the immutable coordinator identity.

    bool readable() const noexcept override
    {
        return has_frame;
    } ///< Valid only until the next resize.

    bool initialize(); ///< Create swapchain and all slots before exposing a usable surface.
    result<void, resource_errc>
    execute(frame_slot& slot); ///< Issue one closed list and protect it through its fence.
    bool create_views();       ///< Retrieve buffers and create RTVs.
    virtual HRESULT
    present_native(bool probe); ///< Native seam for controlled visibility/failure validation.
    result<bool, resource_errc>
    resume_if_visible();   ///< Probe occlusion without recording new GPU commands.
    bool occluded = false; ///< Last native presentation reported occlusion.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv(std::uint32_t index) const; ///< Indexed RTV handle.
    void transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                    D3D12_RESOURCE_STATES after);                 ///< Record barrier.
    std::shared_ptr<native_device> context;                       ///< Retained GPU owner.
    std::shared_ptr<window::detail::presentation_backend> target; ///< Retained native window.
    surface_options options;                     ///< Presentation buffering policy.
    surface_extent extent;                       ///< Requested dimensions, possibly suspended.
    surface_extent backing_extent;               ///< Allocated backbuffer dimensions.
    com_ptr<IDXGISwapChain3> swapchain;          ///< Flip-model swapchain.
    com_ptr<ID3D12DescriptorHeap> views;         ///< RTV descriptors.
    com_ptr<ID3D12GraphicsCommandList> commands; ///< Exclusive coordinator recording list.
    std::pmr::vector<frame_slot> frames;         ///< CPU bookkeeping using injected PMR.
    std::uint32_t descriptor_size = 0;           ///< Native RTV descriptor stride.
    std::uint32_t last_index = 0;                ///< Last submitted backbuffer.
    bool has_frame = false;                      ///< Whether a diagnostic capture is valid.
    std::uint64_t frame_count = 0;               ///< Executed render frames.
};
} // namespace atlas::renderer::detail
