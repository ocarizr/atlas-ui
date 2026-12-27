/** @file @brief Native-only geometry experiment; no production renderer contract changes. */
#pragma once
#include "native_passes.hpp"
#include <stop_token>

namespace atlas::renderer::benchmarks
{
using namespace detail;
constexpr UINT target_size = 1024; ///< Power-of-two coordinates permit exact pixel comparisons.
enum class strategy : std::uint8_t
{
    packets,  ///< Six expanded vertices and one call per quad.
    adjacent, ///< Expanded vertices and one call per adjacent state run.
    indexed,  ///< Four vertices and six indices per quad, coalesced by state run.
    instanced ///< One rectangle record per quad, coalesced by state run.
}; ///< Submission representations.

/// @brief Distinguish admission, validation and backend failure without parsing diagnostics.
enum class study_errc : std::uint8_t
{
    invalid_geometry, ///< Requested geometry exceeds the reproducible fixture.
    cancelled,        ///< Work was rejected before recording.
    native_failure,   ///< A native operation failed.
    timestamp,        ///< The recorded GPU interval is invalid.
    no_paint,         ///< The reference did not paint the first quad.
    mismatch,         ///< Strategy did not match reference pixels.
    side_effect,      ///< Cancelled work changed a queue counter or target.
    draw_count,       ///< Unexpected number of emitted calls.
    validation        ///< Native validation reported errors.
};

/// @brief Borrowed native work returns an explicit status or measured value.
template <class T = void> using study_result = result<T, study_errc>;

/// @brief Explicit boundaries shared by all four representations.
struct scenario
{
    const char* name; ///< Stable output identifier.
    UINT run;         ///< Adjacent quads sharing texture and scissor; never sort across a break.
    bool textured;    ///< Exercise two independent sampled resources.
    bool depth;       ///< Exercise less-equal depth writes with overlapping alpha geometry.
};

/// @brief CPU geometry before native allocation and upload.
struct geometry
{
    std::vector<vertex> vertices; ///< Expanded, indexed, or per-instance rectangle records.
    std::vector<UINT> indices;    ///< Empty unless indexed; 32-bit indices cover the full fixture.
};

study_result<geometry> prepare(strategy mode,
                               UINT count); ///< Deterministic overlapping colored rectangles.
std::shared_ptr<native_pipeline> make_pipeline(native_device& device, scenario shape,
                                               bool instances); ///< Experiment-only instance ABI.
ID3D12Resource* native(const std::shared_ptr<gpu_resource>& value); ///< Borrow retained storage.

/// @brief Keep unlike native input roles named rather than passed as interchangeable pointers.
struct prepared_geometry
{
    strategy mode = strategy::packets;         ///< Native draw representation.
    std::shared_ptr<native_pipeline> pipeline; ///< Compatible shader/input layout.
    std::shared_ptr<gpu_resource> vertices;    ///< Vertex or instance records.
    std::shared_ptr<gpu_resource> indices;     ///< Optional ordered triangle indices.
    std::size_t bytes = 0;                     ///< Logical bytes across both buffers.
};

/// @brief Each sample completes before allocator reset or resource destruction.
class study
{
  public:
    study() = default; ///< Allocate no GPU objects until initialization.
    bool initialize(bool warp,
                    bool debug); ///< Create one offscreen queue and reusable native context.
    ~study(); ///< Drain before releasing any resources, including failed initialization.
    study(const study&) = delete;            ///< Recording state has exactly one coordinator owner.
    study& operator=(const study&) = delete; ///< Never alias a resettable command context.
    study_result<> run(scenario shape, UINT count,
                       bool smoke); ///< Verify pixels before reporting timings.

    const device_info& info() const
    {
        return device_->information;
    } ///< Selected adapter.

  private:
    bool initialize_commands(); ///< Initialize attachment descriptors and command storage.

    /// @brief Independent CPU/GPU observations and the actual emitted call count.
    struct measurement
    {
        double cpu; ///< Reset, bindings, recording, close, execute and signal, excluding wait.
        double gpu; ///< Native timestamps enclosing draws, excluding clears and readback.
        UINT draws; ///< Actual native draw calls emitted.
    };

    /// @brief Record and complete one sample, or reject cancellation before any native work.
    study_result<measurement> submit(const prepared_geometry& input, scenario shape, UINT count,
                                     const std::stop_token& stop = {});
    UINT record_draws(const prepared_geometry& input, scenario shape, UINT count); ///< Stable runs.
    study_result<>
    verify(const prepared_geometry& input, scenario shape, UINT count,
           std::vector<std::byte>& reference); ///< Exact pixels and cancellation side effects.
    std::shared_ptr<gpu_resource>
    upload(std::span<const std::byte> bytes);      ///< Complete setup copy.
    std::shared_ptr<native_device> device_;        ///< Declared first, released last.
    std::shared_ptr<native_resources> resources_;  ///< Native allocations and transfer ownership.
    std::shared_ptr<gpu_resource> target_, depth_; ///< Offscreen attachments.
    std::array<std::shared_ptr<gpu_resource>, 2> textures_; ///< Distinct sampled resources.
    com_ptr<ID3D12DescriptorHeap> colors_, depths_;         ///< Attachment views.
    com_ptr<ID3D12CommandAllocator> allocator_;             ///< Reset only after each sample fence.
    com_ptr<ID3D12GraphicsCommandList> commands_; ///< One coordinator-owned reusable list.
    com_ptr<ID3D12QueryHeap> queries_;            ///< Draw interval endpoints.
    com_ptr<D3D12MA::Allocation> timestamps_;     ///< Fence-protected readback allocation.
    UINT64 frequency_ = 0;                        ///< Queue timestamp ticks per second.
    UINT64 submissions_ = 0; ///< Detect forbidden execution on pre-record cancellation.
};
} // namespace atlas::renderer::benchmarks
