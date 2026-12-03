/** @file @brief SDK-free resolved pass commands passed to a native adapter. */
#pragma once
#include "resource_backend.hpp"
#include <atlas/renderer/passes.hpp>

namespace atlas::renderer::detail
{
/// @brief Native immutable pipeline with reflected binding requirements.
struct gpu_pipeline
{
    virtual ~gpu_pipeline() = default; ///< Release after its protecting fence.
    bool textured = false;             ///< Compiled pixel shader actually reads t0.
};

/// @brief Resource identity and the state expected before one ordered operation.
struct pass_resource
{
    std::shared_ptr<gpu_resource> allocation; ///< Shared ownership through synchronous recording.
    resource_state before = resource_state::copy_destination; ///< Scheduled prior state.
};

/// @brief Resolved native ownership and borrowed numeric parameters; never outlive the pinned
/// frame.
struct resolved_draw
{
    const draw_packet& packet; ///< Borrowed from the snapshot pinned through joined recording.
    std::shared_ptr<gpu_pipeline> pipeline; ///< Native state object.
    pass_resource vertices;                 ///< Vertex input and prior state.
    std::optional<pass_resource> texture;   ///< Optional texture requiring a state transition.
};

/// @brief Resolved attachments and ordered bindings borrowing one submission's pinned snapshot.
struct resolved_pass
{
    const pass_description& description; ///< Borrowed from the submission's pinned snapshot.
    texture_description extent;          ///< Color extent.
    pass_resource color;                 ///< Color allocation and prior state.
    std::optional<pass_resource> depth;  ///< Depth allocation and prior state.
    std::vector<resolved_draw> draws;    ///< Fully resolved before native recording.
};

/// @brief Coordinator-only adapter with bounded in-flight command ownership.
class pass_backend
{
  public:
    virtual ~pass_backend() = default; ///< Drain before native release.
    virtual std::shared_ptr<gpu_pipeline>
    create(const pipeline_description& description) = 0; ///< Compile and reflect.
    /**
     * @brief Consume borrowed parameters and join every accepted task before return or exception.
     * @details The caller pins snapshot storage through this call. Implementations must not retain
     * pass/packet references or task pointers afterward. GPU command storage and allocations follow
     * their separate fence lifetimes; recording and validation failures execute no command lists.
     */
    virtual std::uint64_t submit(std::span<const resolved_pass> passes,
                                 recording_executor* executor, recording_options options,
                                 const diagnostics::services& destinations) = 0;
    virtual recording_statistics last_recording() const = 0; ///< Last successful native recording.

    virtual gpu_timing_statistics gpu_timing() const
    {
        return {};
    } ///< Completed native GPU samples.

    virtual void collect() = 0; ///< Reuse only completed command objects.
};

std::unique_ptr<pass_backend>
make_pass_backend(const std::shared_ptr<resource_backend>& resources,
                  pass_limits limits); ///< Select native implementation.
} // namespace atlas::renderer::detail
