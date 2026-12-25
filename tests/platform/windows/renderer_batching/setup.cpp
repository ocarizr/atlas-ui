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
bool study::initialize(bool warp, bool debug)
{
    auto memory = std::shared_ptr<std::pmr::memory_resource>(std::pmr::new_delete_resource(),
                                                             [](auto*)
                                                             {
                                                             });
    device_options options;
    options.adapter = warp ? adapter_preference::software : adapter_preference::prefer_hardware;
    options.debug = debug ? debug_validation::required : debug_validation::disabled;
    device_ = std::static_pointer_cast<native_device>(make_device(options, std::move(memory)));

    if (!device_)
    {
        return false;
    }

    const std::shared_ptr<device_backend> retained = device_;
    resources_ = std::static_pointer_cast<native_resources>(
        make_resource_backend(retained, resource_limits{}));
    if (!resources_)
    {
        return false;
    }

    target_ = resources_->create(
        texture_description{target_size, target_size, texture_role::color_target});
    depth_ = resources_->create(
        texture_description{target_size, target_size, texture_role::depth_target});
    if (!target_ || !depth_)
    {
        return false;
    }

    const auto output_ready = resources_->transition(target_, resource_state::copy_destination,
                                                     resource_state::render_target);
    if (!output_ready.has_value() || !resources_->wait(*output_ready.value_if()).has_value())
    {
        return false;
    }

    const auto depth_ready = resources_->transition(depth_, resource_state::copy_destination,
                                                    resource_state::depth_write);
    if (!depth_ready.has_value() || !resources_->wait(*depth_ready.value_if()).has_value())
    {
        return false;
    }

    for (UINT index = 0; index < textures_.size(); ++index)
    {
        textures_[index] = resources_->create(texture_description{2, 2, texture_role::sampled});
        if (!textures_[index])
        {
            return false;
        }

        const std::array<std::uint8_t, 16> pixels{
            255, 255, 255, 255, 128, 255, 128, 255,
            255, 128, 255, 255, 128, 128, 255, static_cast<std::uint8_t>(index == 0 ? 255 : 128)};
        const auto issued = resources_->upload(textures_[index], resource_state::copy_destination,
                                               std::as_bytes(std::span{pixels}));
        if (!issued.has_value())
        {
            return false;
        }

        if (!resources_->wait(*issued.value_if()).has_value() ||
            !resources_->view(textures_[index], index))
        {
            return false;
        }
    }

    return initialize_commands();
}

/// @brief Create the command allocator and timestamp storage after resources are available.
bool study::initialize_commands()
{
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.NumDescriptors = 1;
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if (FAILED(device_->gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&colors_))))
    {
        return false;
    }

    device_->gpu->CreateRenderTargetView(native(target_), nullptr,
                                         colors_->GetCPUDescriptorHandleForHeapStart());
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    if (FAILED(device_->gpu->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&depths_))))
    {
        return false;
    }

    device_->gpu->CreateDepthStencilView(native(depth_), nullptr,
                                         depths_->GetCPUDescriptorHandleForHeapStart());
    if (FAILED(device_->gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                    IID_PPV_ARGS(&allocator_))))
    {
        return false;
    }

    if (FAILED(device_->gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(),
                                               nullptr, IID_PPV_ARGS(&commands_))))
    {
        return false;
    }

    if (FAILED(commands_->Close()))
    {
        return false;
    }

    D3D12_QUERY_HEAP_DESC queries{};
    queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    queries.Count = 2;
    if (FAILED(device_->gpu->CreateQueryHeap(&queries, IID_PPV_ARGS(&queries_))))
    {
        return false;
    }

    timestamps_ = resources_->allocate(buffer_desc(2 * sizeof(UINT64)), D3D12_HEAP_TYPE_READBACK,
                                       D3D12_RESOURCE_STATE_COPY_DEST);

    if (FAILED(device_->queue->GetTimestampFrequency(&frequency_)))
    {
        return false;
    }

    return timestamps_ && resources_->refresh().has_value();
}

/// @brief Drain partial initialization and failed measurements.
study::~study()
{
    if (device_)
    {
        device_->drain_noexcept();
    }
}

/// @brief Fully upload setup geometry before any timed draw can reference it.
std::shared_ptr<gpu_resource> study::upload(std::span<const std::byte> bytes)
{
    auto result = resources_->create(buffer_description{bytes.size()});
    if (!result)
    {
        return {};
    }

    const auto issued = resources_->upload(result, resource_state::copy_destination, bytes);
    if (!issued.has_value() || !resources_->wait(*issued.value_if()).has_value() ||
        !resources_->refresh().has_value())
    {
        return {};
    }

    return result;
}
} // namespace atlas::renderer::benchmarks
