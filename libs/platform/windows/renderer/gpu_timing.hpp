/** @file @brief Bounded per-frame calibrated timestamp/readback ownership. */
#pragma once
#include "gpu_clock.hpp"
#include "native_renderer.hpp"
#include <atlas/renderer/recording.hpp>

namespace atlas::renderer::detail
{
/// @brief Reusable queries; inspect only after the protecting frame fence completes.
class gpu_frame_timer
{
  public:
    static constexpr std::uint32_t max_passes = 64; ///< Optional query budget per frame.
    /// @brief Allocate lazily and sample a fresh clock anchor only for enabled instrumentation.
    void prepare(native_device& device, const diagnostics::services& destinations,
                 std::size_t passes, gpu_timing_statistics& statistics);
    /// @brief Stamp one scope's ordered start; zero is the complete frame.
    void begin(ID3D12GraphicsCommandList& commands, std::uint32_t scope = 0) const;
    /// @brief Stamp an endpoint; the frame endpoint resolves all admitted pairs.
    void end(ID3D12GraphicsCommandList& commands, std::uint32_t scope = 0) const;
    /// @brief Read once after the frame fence, accounting for unavailable or rejected intervals.
    std::optional<double> collect(native_device& device, gpu_timing_statistics& statistics);
    void cancel(gpu_timing_statistics& statistics); ///< Discard unpublished queries without reads.
    diagnostics::event_context context() const;     ///< CPU correlation for this frame submission.

    void mark_submission(); ///< Retain CPU source endpoint immediately before queue execution.

  private:
    com_ptr<ID3D12QueryHeap> queries_; ///< Fixed frame and pass query pairs.
    com_ptr<ID3D12Resource> readback_; ///< Fixed bounded native readback payload.
#if ATLAS_PROFILING_ENABLED
    std::uint64_t frequency_ = 0; ///< Queue ticks per second.
#endif
    std::uint64_t frame_ = 0;  ///< Process-local renderer provenance for CPU/GPU correlation.
    std::uint32_t scopes_ = 0; ///< Admitted frame and pass intervals.
    diagnostics::profiler::clock::time_point submitted_; ///< CPU source of the queue/GPU flow.
    std::thread::id coordinator_; ///< Original CPU source track, independent of later collection.
    std::optional<gpu_clock_sample> calibration_; ///< Fresh anchor for this submission.
    diagnostics::services destinations_; ///< Retained only through completion/cancellation.
};
} // namespace atlas::renderer::detail
