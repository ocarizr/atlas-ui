/** @file @brief Fence-owned offscreen fixtures for native geometry measurements. */
#include "study.hpp"

namespace atlas::renderer::benchmarks
{
/// @brief Borrow a native allocation without changing its owner or retirement boundary.
ID3D12Resource* native(const std::shared_ptr<gpu_resource>& value)
{
    return static_cast<native_resource*>(value.get())->get();
}

/// @brief Initialize immutable fixtures outside the measured recording interval.
study::study(bool warp, bool debug)
{
    auto memory = std::shared_ptr<std::pmr::memory_resource>(std::pmr::new_delete_resource(),
                                                             [](auto*)
                                                             {
                                                             });
    device_options options;
    options.adapter = warp ? adapter_preference::software : adapter_preference::prefer_hardware;
    options.debug = debug ? debug_validation::required : debug_validation::disabled;
    device_ = std::make_shared<native_device>(options, std::move(memory));
    resources_ = std::make_shared<native_resources>(device_, resource_limits{});
    target_ = resources_->create(
        texture_description{target_size, target_size, texture_role::color_target});
    depth_ = resources_->create(
        texture_description{target_size, target_size, texture_role::depth_target});
    resources_->wait(resources_->transition(target_, resource_state::copy_destination,
                                            resource_state::render_target));
    resources_->wait(resources_->transition(depth_, resource_state::copy_destination,
                                            resource_state::depth_write));
    for (UINT index = 0; index < textures_.size(); ++index)
    {
        textures_[index] = resources_->create(texture_description{2, 2, texture_role::sampled});
        const std::array<std::uint8_t, 16> pixels{
            255, 255, 255, 255, 128, 255, 128, 255,
            255, 128, 255, 255, 128, 128, 255, static_cast<std::uint8_t>(index == 0 ? 255 : 128)};
        resources_->wait(resources_->upload(textures_[index], resource_state::copy_destination,
                                            std::as_bytes(std::span{pixels})));
        resources_->view(textures_[index], index);
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.NumDescriptors = 1;
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    check(device_->gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&colors_)),
          "create study RTV heap");
    device_->gpu->CreateRenderTargetView(native(target_), nullptr,
                                         colors_->GetCPUDescriptorHandleForHeapStart());
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    check(device_->gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&depths_)),
          "create study DSV heap");
    device_->gpu->CreateDepthStencilView(native(depth_), nullptr,
                                         depths_->GetCPUDescriptorHandleForHeapStart());
    check(device_->gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                               IID_PPV_ARGS(&allocator_)),
          "create study allocator");
    check(device_->gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(),
                                          nullptr, IID_PPV_ARGS(&commands_)),
          "create study list");
    check(commands_->Close(), "close initial study list");
    D3D12_QUERY_HEAP_DESC queries{};
    queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    queries.Count = 2;
    check(device_->gpu->CreateQueryHeap(&queries, IID_PPV_ARGS(&queries_)),
          "create study timestamps");
    timestamps_ = resources_->allocate(buffer_desc(2 * sizeof(UINT64)), D3D12_HEAP_TYPE_READBACK,
                                       D3D12_RESOURCE_STATE_COPY_DEST);
    check(device_->queue->GetTimestampFrequency(&frequency_), "query study timestamp frequency");
    resources_->collect(resources_->completed());
}

/// @brief Drain even when a measurement or pixel assertion throws.
study::~study()
{
    device_->drain_noexcept();
}

/// @brief Fully upload setup geometry before any timed draw can reference it.
std::shared_ptr<gpu_resource> study::upload(std::span<const std::byte> bytes)
{
    auto result = resources_->create(buffer_description{bytes.size()});
    resources_->wait(resources_->upload(result, resource_state::copy_destination, bytes));
    resources_->collect(resources_->completed());
    return result;
}
} // namespace atlas::renderer::benchmarks
