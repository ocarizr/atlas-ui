/** @file @brief Adapter selection, queue ownership, and bounded GPU completion. */
#include "native_renderer.hpp"
#include "surface_backend.hpp"
#include <atlas/renderer/recording.hpp>
#include <chrono>
#include <exception>

namespace atlas::renderer::detail
{
/// @brief Retain device policy for checked native initialization.
native_device::native_device(device_options policy,
                             std::shared_ptr<std::pmr::memory_resource> resource)
    : options(policy), memory(std::move(resource))
{
    if (!memory)
    {
        memory = std::shared_ptr<std::pmr::memory_resource>(std::pmr::new_delete_resource(),
                                                            [](auto*)
                                                            {
                                                            });
    }
}

/// @brief Enable the validation layer before creating any D3D12 objects.
bool native_device::initialize_debug_layer()
{
    com_ptr<ID3D12Debug> debug;
    if (options.debug != debug_validation::disabled)
    {
        const auto result = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
        if (options.debug == debug_validation::required)
        {
            if (FAILED(result))
            {
                return false;
            }
        }

        if (SUCCEEDED(result))
        {
            debug->EnableDebugLayer();
            information.debug_layer_active = true;
        }
    }

    return true;
}

/// @brief Create the DXGI factory, device and graphics queue in dependency order.
bool native_device::initialize()
{
    if (identity == 0)
    {
        return false;
    }

    if (!initialize_debug_layer())
    {
        return false;
    }

    if (FAILED(CreateDXGIFactory2(information.debug_layer_active ? DXGI_CREATE_FACTORY_DEBUG : 0,
                                  IID_PPV_ARGS(&factory))))
    {
        return false;
    }

    com_ptr<IDXGIAdapter1> selected;
    if (options.adapter == adapter_preference::prefer_hardware)
    {
        for (UINT index = 0;; ++index)
        {
            com_ptr<IDXGIAdapter1> candidate;
            const auto result = factory->EnumAdapterByGpuPreference(
                index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate));
            if (result == DXGI_ERROR_NOT_FOUND)
            {
                break;
            }

            if (FAILED(result))
            {
                return false;
            }

            DXGI_ADAPTER_DESC1 description{};
            if (FAILED(candidate->GetDesc1(&description)))
            {
                return false;
            }

            if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0 &&
                SUCCEEDED(
                    D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu))))
            {
                selected = candidate;
                break;
            }
        }
    }

    if (!selected)
    {
        if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&selected))))
        {
            return false;
        }

        if (FAILED(D3D12CreateDevice(selected.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu))))
        {
            return false;
        }
    }

    DXGI_ADAPTER_DESC1 description{};
    if (FAILED(selected->GetDesc1(&description)))
    {
        return false;
    }

    information.software = (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
    const int length =
        WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, nullptr, 0, nullptr, nullptr);
    std::string name(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, name.data(), length, nullptr,
                        nullptr);
    if (!name.empty())
    {
        name.pop_back();
    }

    information.adapter_name = std::move(name);
    D3D12MA::ALLOCATOR_DESC allocation_policy{};
    allocation_policy.pDevice = gpu.Get();
    allocation_policy.pAdapter = selected.Get();
    if (FAILED(D3D12MA::CreateAllocator(&allocation_policy, &allocations)))
    {
        return false;
    }

    return initialize_queue();
}

/// @brief Establish the graphics timeline and event after a device and allocator exist.
bool native_device::initialize_queue()
{
    D3D12_COMMAND_QUEUE_DESC queue_description{};
    queue_description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(gpu->CreateCommandQueue(&queue_description, IID_PPV_ARGS(&queue))))
    {
        return false;
    }

    if (FAILED(gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
    {
        return false;
    }

    if (!create_triangle_pipeline(*this))
    {
        return false;
    }

    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return event != nullptr;
}

/// @brief Release retained resources on the owner thread after outstanding work completes.
native_device::~native_device()
{
    if (event != nullptr)
    {
        drain_noexcept();
        CloseHandle(event);
    }
}

/// @brief Reject exhausted timelines without signaling the removal sentinel.
result<std::uint64_t, device_errc> native_device::try_signal() noexcept
{
    using outcome = result<std::uint64_t, device_errc>; ///< Issued queue value.
    if (!owns_thread())
    {
        return outcome::failure(device_errc::wrong_owner);
    }

    if (next_fence >= UINT64_MAX - 1)
    {
        return outcome::failure(device_errc::timeline_exhausted);
    }

    if (health().lost())
    {
        return outcome::failure(device_errc::lost);
    }

    const auto value = next_fence + 1;
    if (FAILED(queue->Signal(fence.Get(), value)))
    {
        return outcome::failure(health().lost() ? device_errc::lost : device_errc::wait_failed);
    }

    next_fence = value;
    return outcome::success(value);
}

/// @brief Register one completion event and recheck the fence against a fixed deadline.
result<void, device_errc> native_device::try_wait(std::uint64_t value) noexcept
{
    using wait_result = result<void, device_errc>; ///< Checked coordinator wait.
    if (!owns_thread())
    {
        return wait_result::failure(device_errc::wrong_owner);
    }

    if (health().lost())
    {
        return wait_result::failure(device_errc::lost);
    }

    const auto completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX)
    {
        return wait_result::failure(device_errc::lost);
    }

    if (completed >= value)
    {
        return wait_result::success();
    }

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(options.gpu_wait_timeout_ms);
    if (FAILED(fence->SetEventOnCompletion(value, event)))
    {
        return wait_result::failure(health().lost() ? device_errc::lost : device_errc::wait_failed);
    }

    for (;;)
    {
        const auto current = fence->GetCompletedValue();
        if (current == UINT64_MAX)
        {
            return wait_result::failure(device_errc::lost);
        }

        if (current >= value)
        {
            return wait_result::success();
        }

        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   deadline - std::chrono::steady_clock::now())
                                   .count();
        if (remaining <= 0 ||
            WaitForSingleObject(event, static_cast<DWORD>(remaining)) != WAIT_OBJECT_0)
        {
            return wait_result::failure(health().lost() ? device_errc::lost
                                                        : device_errc::wait_failed);
        }
    }
}

/// @brief Signal after all previous work and wait for that fence only.
result<void, device_errc> native_device::try_wait_idle() noexcept
{
    const auto issued = try_signal();
    if (const auto* error = issued.error_if())
    {
        return result<void, device_errc>::failure(*error);
    }

    return try_wait(*issued.value_if());
}

/// @brief Drain safely; terminate rather than release resources still used by a live GPU.
void native_device::drain_noexcept() noexcept
{
    if (owner != std::this_thread::get_id())
    {
        std::terminate();
    }

    if (!health().lost())
    {
        const auto drained = next_fence >= UINT64_MAX - 1 ? try_wait(next_fence) : try_wait_idle();
        if (!drained.has_value() && !health().lost())
        {
            std::terminate();
        }
    }
}

/// @brief Count D3D12 corruption and error diagnostics when validation is enabled.
result<std::uint64_t, device_errc> native_device::errors() const
{
    using count_result = result<std::uint64_t, device_errc>; ///< Validated diagnostic count.
    com_ptr<ID3D12InfoQueue> messages;
    if (FAILED(gpu.As(&messages)))
    {
        return information.debug_layer_active ? count_result::failure(device_errc::query_failed)
                                              : count_result::success(0);
    }

    std::uint64_t count = 0;
    for (UINT64 index = 0; index < messages->GetNumStoredMessages(); ++index)
    {
        SIZE_T length = 0;
        if (FAILED(messages->GetMessage(index, nullptr, &length)))
        {
            return count_result::failure(device_errc::query_failed);
        }

        /// @brief Own aligned allocator storage for one variable-length native diagnostic.
        std::vector<std::byte> storage(length);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        if (FAILED(messages->GetMessage(index, message, &length)))
        {
            return count_result::failure(device_errc::query_failed);
        }

        if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        {
            ++count;
        }
    }

    return count_result::success(count);
}

/// @brief Construct the selected backend while retaining the CPU allocation resource.
std::shared_ptr<device_backend> make_device(device_options options,
                                            std::shared_ptr<std::pmr::memory_resource>&& memory)
{
    auto backend = std::make_shared<native_device>(options, std::move(memory));
    if (!backend->initialize())
    {
        return {};
    }

    return backend;
}

/// @brief Retain the device and native window when creating a presentation surface.
std::unique_ptr<surface_backend>
make_surface(const std::shared_ptr<device_backend>& device,
             std::shared_ptr<window::detail::presentation_backend>&& target,
             surface_options options)
{
    auto surface = std::make_unique<native_surface>(std::static_pointer_cast<native_device>(device),
                                                    std::move(target), options);
    if (!surface->initialize())
    {
        return {};
    }

    return surface;
}
} // namespace atlas::renderer::detail

namespace atlas::renderer
{
/// @brief Report native backend availability without allocating graphics resources.
bool backend_available() noexcept
{
    return true;
}
} // namespace atlas::renderer
