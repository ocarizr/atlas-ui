/** @file @brief Fence-harvested GPU durations aligned through fresh native clock calibrations. */
#include "gpu_timing.hpp"
#include <algorithm>
#include <charconv>
#include <cstring>

namespace atlas::renderer::detail
{
namespace
{
/// @brief One frame pair plus a fixed number of optional pass pairs.
[[maybe_unused]] constexpr std::uint32_t query_count = 2 * (gpu_frame_timer::max_passes + 1);
/// @brief Native payload limit independent of caller pass counts.
[[maybe_unused]] constexpr std::size_t query_bytes = query_count * sizeof(std::uint64_t);

#if ATLAS_PROFILING_ENABLED
/// @brief Bridge QPC to steady time without assuming identical epochs or units.
std::optional<gpu_clock_sample> calibrate(native_device& device)
{
    LARGE_INTEGER frequency{}, before{}, after{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0 ||
        !QueryPerformanceCounter(&before))
    {
        return std::nullopt;
    }

    const auto steady = diagnostics::profiler::clock::now();
    if (!QueryPerformanceCounter(&after) || after.QuadPart < before.QuadPart)
    {
        return std::nullopt;
    }

    std::uint64_t gpu = 0, cpu = 0;
    if (FAILED(device.queue->GetClockCalibration(&gpu, &cpu)))
    {
        return std::nullopt;
    }

    const auto midpoint = before.QuadPart + (after.QuadPart - before.QuadPart) / 2;
    const auto anchor = static_cast<std::uint64_t>(midpoint);
    const auto distance = cpu >= anchor ? cpu - anchor : anchor - cpu;
    const auto seconds = static_cast<double>(distance) / static_cast<double>(frequency.QuadPart);
    if (seconds > 60)
    {
        return std::nullopt;
    }

    const auto offset = std::chrono::duration_cast<diagnostics::profiler::clock::duration>(
        std::chrono::duration<double>(cpu >= anchor ? seconds : -seconds));
    const auto width = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::duration<double>(static_cast<double>(after.QuadPart - before.QuadPart) /
                                      static_cast<double>(frequency.QuadPart)));
    return gpu_clock_sample{gpu, steady + offset, width};
}
#endif
} // namespace

/// @brief Optional diagnostics failures never fail rendering or change queue power policy.
void gpu_frame_timer::prepare(native_device& device, const diagnostics::services& destinations,
                              std::size_t passes, gpu_timing_statistics& statistics)
{
#if ATLAS_PROFILING_ENABLED
    destinations_ = destinations;
    scopes_ = 0;
    frame_ = 0;
    calibration_.reset();
    if (!destinations_.profile || !destinations_.profile->enabled())
    {
        destinations_ = {};
        return;
    }
    frame_ = next_identity();
    scopes_ = 1 + static_cast<std::uint32_t>(std::min<std::size_t>(passes, max_passes));
    statistics.dropped_intervals += passes - (scopes_ - 1);
    const auto allocate = [&]
    {
        if (FAILED(device.queue->GetTimestampFrequency(&frequency_)))
        {
            return false;
        }

        if (!frequency_)
        {
            return false;
        }

        if (!queries_)
        {
            D3D12_QUERY_HEAP_DESC queries{};
            queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            queries.Count = query_count;
            if (FAILED(device.gpu->CreateQueryHeap(&queries, IID_PPV_ARGS(&queries_))))
            {
                return false;
            }

            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = query_bytes;
            buffer.Height = 1;
            buffer.DepthOrArraySize = 1;
            buffer.MipLevels = 1;
            buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(device.gpu->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                                                           D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                           IID_PPV_ARGS(&readback_))))
            {
                return false;
            }
        }

        return true;
    };
    if (!allocate())
    {
        queries_.Reset();
        readback_.Reset();
        diagnostics::write(destinations_, diagnostics::log_level::warning, "renderer.gpu",
                           "GPU timing allocation unavailable");
        statistics.dropped_intervals += scopes_;
        scopes_ = 0;
        return;
    }
    calibration_ = calibrate(device);
#else
    (void)device;
    (void)destinations;
    (void)passes;
    (void)statistics;
#endif
}

/// @brief Disjoint scope indices are written only by their ordered endpoint command lists.
void gpu_frame_timer::begin(ID3D12GraphicsCommandList& commands, std::uint32_t scope) const
{
#if ATLAS_PROFILING_ENABLED
    if (scope < scopes_)
    {
        commands.EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * scope);
    }
#else
    (void)commands;
    (void)scope;
#endif
}

/// @brief Only the frame endpoint resolves the complete initialized contiguous query range.
void gpu_frame_timer::end(ID3D12GraphicsCommandList& commands, std::uint32_t scope) const
{
#if ATLAS_PROFILING_ENABLED
    if (scope < scopes_)
    {
        commands.EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * scope + 1);
        if (!scope)
        {
            commands.ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2 * scopes_,
                                      readback_.Get(), 0);
        }
    }
#else
    (void)commands;
    (void)scope;
#endif
}

/// @brief Distinct provenance namespace links coordinator, worker batches and GPU intervals.
diagnostics::event_context gpu_frame_timer::context() const
{
    diagnostics::event_context result;
    result.id = frame_;
    result.origin = "renderer.frame";
    return result;
}

/// @brief Capture the endpoint only when queries are active; publish after successful calibration.
void gpu_frame_timer::mark_submission()
{
#if ATLAS_PROFILING_ENABLED
    if (scopes_)
    {
        submitted_ = diagnostics::profiler::clock::now();
        coordinator_ = std::this_thread::get_id();
    }
#endif
}

/// @brief Unsubmitted command lists cannot publish timestamps or retain capture owners.
void gpu_frame_timer::cancel(gpu_timing_statistics& statistics)
{
    if (scopes_)
    {
        ++statistics.cancelled_frames;
        statistics.dropped_intervals += scopes_;
    }

    scopes_ = 0;
    destinations_ = {};
    calibration_.reset();
}

/// @brief Fence completion permits mapping; a fresh second calibration bounds drift/staleness.
std::optional<double> gpu_frame_timer::collect(native_device& device,
                                               gpu_timing_statistics& statistics)
{
#if ATLAS_PROFILING_ENABLED
    const auto scopes = std::exchange(scopes_, 0);
    auto destinations = std::move(destinations_);
    if (!scopes)
    {
        return std::nullopt;
    }
    const D3D12_RANGE range{0, static_cast<std::size_t>(scopes) * 2 * sizeof(std::uint64_t)};
    void* mapped = nullptr;
    if (FAILED(readback_->Map(0, &range, &mapped)))
    {
        statistics.dropped_intervals += scopes;
        return std::nullopt;
    }
    std::array<std::uint64_t, query_count> ticks{};
    std::memcpy(ticks.data(), mapped, range.End);
    const D3D12_RANGE written{0, 0};
    readback_->Unmap(0, &written);
    if (ticks[1] < ticks[0])
    {
        statistics.dropped_intervals += scopes;
        return std::nullopt;
    }
    const auto duration =
        static_cast<double>(ticks[1] - ticks[0]) * 1e6 / static_cast<double>(frequency_);
    (void)destinations.profile->counter("renderer.gpu.duration_us", "renderer.gpu", duration);
    const auto last = calibrate(device);
    const auto interval = calibration_ && last
                              ? correlate_gpu(*calibration_, *last, frequency_, ticks[0], ticks[1])
                              : std::nullopt;
    if (!interval || interval->first < submitted_)
    {
        ++statistics.calibration_failures;
        statistics.dropped_intervals += scopes;
        return duration;
    }
    auto metadata = context();
    (void)destinations.profile->flow("renderer.queue.gpu", "renderer.gpu", submitted_,
                                     diagnostics::flow_phase::begin, metadata, coordinator_);
    metadata.device_track = device.identity;
    (void)destinations.profile->flow("renderer.queue.gpu", "renderer.gpu", interval->first,
                                     diagnostics::flow_phase::end, metadata);
    for (std::uint32_t scope = 0; scope < scopes; ++scope)
    {
        const auto offset = static_cast<std::size_t>(scope) * 2;
        const auto aligned =
            ticks[offset] >= ticks[0] && ticks[offset + 1] <= ticks[1]
                ? correlate_gpu(*calibration_, *last, frequency_, ticks[offset], ticks[offset + 1])
                : std::nullopt;
        metadata.parent_id = scope ? frame_ : 0;
        metadata.id = scope ? next_identity() : frame_;
        std::array<char, 32> label{};
        constexpr std::string_view prefix = "renderer.gpu.pass.";
        std::copy(prefix.begin(), prefix.end(), label.begin());
        const auto number = std::to_chars(label.data() + prefix.size(), label.data() + label.size(),
                                          scope ? scope - 1 : 0);
        const auto name =
            scope ? std::string_view{label.data(),
                                     static_cast<std::size_t>(number.ptr - label.data())}
                  : std::string_view{"renderer.gpu.frame"};
        if (!aligned || !destinations.profile->duration(name, "renderer.gpu", aligned->first,
                                                        aligned->second, metadata))
        {
            ++statistics.dropped_intervals;
        }
        else if (scope)
        {
            ++statistics.completed_passes;
        }
    }
    return duration;
#else
    (void)device;
    (void)statistics;
    return std::nullopt;
#endif
}
} // namespace atlas::renderer::detail
