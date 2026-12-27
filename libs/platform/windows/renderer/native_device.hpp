/** @file @brief D3D12 device and graphics queue state, never exposed to library consumers. */
#pragma once
#include "device_backend.hpp"
#include "windows_graphics.hpp"
#include <D3D12MemAlloc.h>

namespace atlas::renderer::detail
{
/// @brief COM pointer used only inside the native backend.
template <class T> using com_ptr = Microsoft::WRL::ComPtr<T>;

/// @brief Owner-thread GPU context shared by all its surfaces.
class native_device final : public device_backend
{
  public:
    /// @brief Select an adapter and create a single graphics queue, fence and startup pipeline.
    native_device(device_options options, std::shared_ptr<std::pmr::memory_resource> memory);
    /// @brief Release retained resources on the owner thread after outstanding work completes.
    ~native_device() override;

    /// @brief Report the selected adapter and whether native debug validation is active.
    device_info info() const override
    {
        return information;
    }

    bool initialize_debug_layer(); ///< Enable optional validation before creating a device.
    bool initialize_queue();       ///< Create graphics queue, fence, pipeline and completion event.
    bool initialize();             ///< Select an adapter and establish the graphics device.
    /// @brief Count D3D12 corruption and error diagnostics when validation is enabled.
    result<std::uint64_t, device_errc> errors() const override;
    result<std::uint64_t, device_errc>
    try_signal() noexcept; ///< Check owner and reserved fence values.
    result<void, device_errc>
    try_wait(std::uint64_t value) noexcept; ///< Observe a bounded device wait.
    result<void, device_errc>
    try_wait_idle() noexcept override; ///< Signal and wait through all previous commands.
    void drain_noexcept() noexcept; ///< Fatal on timeout of a live device, avoiding unsafe resource
                                    ///< release.
    device_status health() const override; ///< Classify the original removal reason.
    device_options options;                ///< Native initialization policy.
    std::shared_ptr<std::pmr::memory_resource>
        memory;                     ///< Pins caller-selected CPU allocation resource.
    device_info information;        ///< Observable selected backend.
    com_ptr<IDXGIFactory6> factory; ///< DXGI factory.
    com_ptr<ID3D12Device> gpu;      ///< D3D12 device.
    com_ptr<D3D12MA::Allocator>
        allocations;                       ///< GPU heap suballocation, released before the device.
    com_ptr<ID3D12CommandQueue> queue;     ///< Exclusive graphics submission queue.
    com_ptr<ID3D12Fence> fence;            ///< Monotonic queue completion timeline.
    com_ptr<ID3D12RootSignature> root;     ///< Empty foundation root signature.
    com_ptr<ID3D12PipelineState> pipeline; ///< Builtin triangle pipeline.
    HANDLE event = nullptr;                ///< Fence completion event.
    std::uint64_t next_fence = 0;          ///< Last allocated fence value.
};

bool create_triangle_pipeline(
    native_device& context); ///< Compile builtin shaders once from memory.
} // namespace atlas::renderer::detail
