/**
 * @file
 * @brief Immutable generic draw packets, fixed shader ABI and ordered offscreen passes.
 */
#pragma once
#include <atlas/renderer/recording.hpp>
#include <atlas/renderer/resources.hpp>
#include <optional>
#include <vector>

namespace atlas::renderer
{
/// @brief Fixed interleaved vertex ABI used by generic 2D and 3D geometry.
struct vertex
{
    std::array<float, 3> position{};        ///< Clip-space input before the draw transform.
    std::array<float, 4> color{1, 1, 1, 1}; ///< Linear modulation color.
    std::array<float, 2> uv{};              ///< Texture coordinates.
};
/// @brief Builtin shaders or caller-provided in-memory HLSL using the same ABI.
enum class shader_program : std::uint8_t
{
    colored,  ///< Interpolated vertex color.
    textured, ///< Texture multiplied by interpolated color.
    custom,   ///< Trusted HLSL using the documented draw and material bindings.
    coverage  ///< R8 linear coverage modulates glyph or mask opacity.
};
/// @brief Color composition policy, independent of UI concepts.
enum class blend_mode : std::uint8_t
{
    opaque,             ///< Replace destination.
    straight_alpha,     ///< Multiply source RGB by source alpha.
    premultiplied_alpha ///< Source RGB already includes alpha.
};
/// @brief Optional D32 depth testing.
enum class depth_mode : std::uint8_t
{
    disabled,   ///< No depth attachment.
    read_write, ///< Less-or-equal comparison and depth writes.
    read_only   ///< Less-or-equal comparison without depth writes.
};

/// @brief Optional exact pixel resource contract for reusable material shader families.
enum class pixel_resource_policy : std::uint8_t
{
    infer,                ///< Preserve the generic shader reflection behavior.
    constants_only,       ///< Require 64 bytes at pixel b1 and forbid t0.
    constants_and_texture ///< Require 16 bytes at pixel b1 and a texture at t0.
};

/// @brief Immutable pipeline creation input; no shader file access is performed.
struct pipeline_description
{
    shader_program program = shader_program::colored; ///< Builtin default.
    blend_mode blend = blend_mode::opaque;            ///< Color blend equation.
    depth_mode depth = depth_mode::disabled;          ///< Depth attachment compatibility.
    bool linear_sampling = true;              ///< Clamp sampler uses linear or nearest filtering.
    std::string source;                       ///< Custom shader source, bounded to 1 MiB.
    std::string vertex_entry = "vertex_main"; ///< Custom vertex entry identifier.
    std::string pixel_entry = "pixel_main";   ///< Custom pixel entry identifier.
    bool pixel_parameters = false;            ///< Opt in to sixteen float constants at pixel b1.
    texture_format color_format = texture_format::rgba8_unorm; ///< Required attachment format.
    pixel_resource_policy pixel_resources = pixel_resource_policy::infer; ///< Reflection policy.
    bool builtin_vertex = false; ///< Use the fixed vertex shader with a custom pixel program.
    bool valid() const noexcept; ///< Check shader source and policy before compilation.
    bool operator==(const pipeline_description&) const = default; ///< Compare all cache inputs.
};

/// @brief Reflected 32-bit float variable in the opt-in pixel b1 buffer.
struct pixel_constant
{
    std::string name;              ///< Authored HLSL variable.
    std::uint32_t byte_offset = 0; ///< Offset in the packed constant buffer.
    std::uint32_t components = 0;  ///< One scalar or up to four vector components.
    bool vector = false;           ///< Whether to qualify components with swizzles.
};

/// @brief Reflect a custom b1 constant buffer with a checked compiler outcome.
resource_result<std::vector<pixel_constant>>
try_reflect_pixel_constants(const pipeline_description& description) noexcept;
/// @brief Distinct identity for fence-retired graphics pipelines.
struct pipeline_tag;
/// @brief Renderer-local generation and provenance.
using pipeline_handle = resource_handle<pipeline_tag>;

/// @brief Integer pixel rectangle for a draw's optional scissor.
struct pixel_rectangle
{
    std::uint32_t left = 0;   ///< Inclusive left edge.
    std::uint32_t top = 0;    ///< Inclusive top edge.
    std::uint32_t right = 0;  ///< Exclusive right edge.
    std::uint32_t bottom = 0; ///< Exclusive bottom edge.
};

/// @brief Pixel viewport; depth maps to the standard zero-to-one interval.
struct pixel_viewport
{
    float x = 0;      ///< Left edge.
    float y = 0;      ///< Top edge.
    float width = 0;  ///< Positive width within the attachment.
    float height = 0; ///< Positive height within the attachment.
};

/// @brief Value-only triangle-list command; handles resolve only on the coordinator.
struct draw_packet
{
    pipeline_handle pipeline;       ///< Pipeline owner and generation.
    buffer_handle vertices;         ///< Fully initialized interleaved vertex buffer.
    descriptor_handle texture;      ///< Required only when the shader reads t0.
    std::uint32_t first_vertex = 0; ///< Starting vertex in the buffer.
    std::uint32_t vertex_count = 0; ///< Positive multiple of three.
    std::array<float, 16> transform{1, 0, 0, 0, 0, 1, 0, 0,
                                    0, 0, 1, 0, 0, 0, 0, 1}; ///< Row-major b0 matrix.
    std::array<float, 4> tint{1, 1, 1, 1};                   ///< b0 color multiplier.
    std::optional<pixel_rectangle> scissor;                  ///< Defaults to the full attachment.
    std::optional<pixel_viewport> viewport;                  ///< Defaults to the full attachment.
    std::array<float, 16> pixel_parameters{};                ///< Optional custom shader b1 payload.
};
/// @brief Attachment initialization contract.
enum class load_action : std::uint8_t
{
    clear, ///< Initialize the entire attachment.
    load   ///< Require previously initialized stored contents.
};
/// @brief Whether later passes may observe the resulting attachment contents.
enum class store_action : std::uint8_t
{
    store,  ///< Publish initialized contents.
    discard ///< Contents become undefined after this pass.
};

/// @brief Single RGBA8 color attachment with explicit load/store semantics.
struct color_attachment
{
    texture_handle target;                        ///< Must have color_target role.
    load_action load = load_action::clear;        ///< Initialization policy.
    std::array<float, 4> clear_color{0, 0, 0, 1}; ///< Finite normalized RGBA.
    store_action store = store_action::store;     ///< Visibility to subsequent passes.
};

/// @brief Optional D32 attachment matching the color extent.
struct depth_attachment
{
    texture_handle target;                    ///< Must have depth_target role.
    load_action load = load_action::clear;    ///< Initialization policy.
    float clear_depth = 1;                    ///< Finite value in [0,1].
    store_action store = store_action::store; ///< Visibility to subsequent passes.
};

/// @brief Ordered draws sharing attachment and load/store state.
struct pass_description
{
    color_attachment color;                ///< Required color output.
    std::optional<depth_attachment> depth; ///< Optional matching depth output.
    std::vector<draw_packet> draws;        ///< Stable submission order.
};

/**
 * @brief Immutable snapshot with allocation-free shared-owner copies.
 * @details Construction copies mutable caller descriptions and nested draws once. Reuse this
 * snapshot for unchanged content instead of reconstructing it. Handles remain non-owning
 * identities; copying a snapshot does not retain GPU resources or make released handles valid.
 */
class frame_plan
{
  public:
    /// @brief Fixed nonempty arrays can establish the invariant at compile time.
    template <std::size_t Count>
        requires(Count > 0)
    explicit frame_plan(const std::array<pass_description, Count>& passes)
        : frame_plan(std::span<const pass_description>{passes})
    {
    }

    /// @brief Borrow immutable values while at least one owner of this snapshot remains alive.
    std::span<const pass_description> passes() const noexcept;

    /// @brief Validate dynamic input before publishing an immutable snapshot.
    static auto try_create(std::span<const pass_description> passes) noexcept;

  private:
    explicit frame_plan(
        std::span<const pass_description> passes); ///< Only after nonempty validation.
    std::shared_ptr<const std::vector<pass_description>> passes_; ///< No writable aliases escape.
};

/// @brief Reject empty frames before taking an immutable snapshot.
inline auto frame_plan::try_create(std::span<const pass_description> passes) noexcept
{
    using snapshot = resource_result<frame_plan>; ///< Immutable frame or empty input.
    if (passes.empty())
    {
        return snapshot::failure(resource_errc::invalid_description);
    }

    return snapshot::success(frame_plan{passes});
}

/// @brief Hard limits include retired pipelines and in-flight command batches.
struct pass_limits
{
    std::uint32_t max_pipelines = 64;        ///< Pipeline slots.
    std::uint32_t max_passes = 32;           ///< Passes per submission.
    std::uint32_t max_draws = 4096;          ///< Draws across one submission.
    std::uint32_t max_frames = 3;            ///< In-flight submissions, with nonblocking admission.
    std::uint32_t max_recording_batches = 8; ///< Exclusive contexts per in-flight frame.
    bool valid() const noexcept;             ///< Check registry, frame and recording capacities.
};

/// @brief First failure in ordered CPU validation before command recording.
enum class frame_errc : std::uint8_t
{
    wrong_thread,          ///< Validation requires the resource coordinator.
    recording,             ///< Active recording pins this registry.
    invalid_handle,        ///< A resource, descriptor or pipeline cannot be resolved.
    invalid_action,        ///< Unsupported attachment action.
    uninitialized_load,    ///< Attachment load requires initialized contents.
    invalid_color,         ///< Clear color must be finite normalized RGBA.
    invalid_constants,     ///< Draw constants must be finite.
    invalid_scissor,       ///< Scissor exceeds attachment bounds.
    invalid_viewport,      ///< Viewport exceeds attachment bounds.
    incompatible_depth,    ///< Pipeline and depth attachment are incompatible.
    incompatible_format,   ///< Pipeline color format does not match the attachment.
    invalid_vertices,      ///< Draw requires initialized in-bounds triangle vertices.
    invalid_coverage,      ///< Coverage shader requires a linear R8 texture.
    feedback,              ///< Attachment feedback is forbidden.
    uninitialized_texture, ///< Texture input requires initialized stored contents.
    unexpected_texture,    ///< Pipeline does not consume a texture binding.
    pass_limit,            ///< Frame pass limit exceeded.
    draw_limit,            ///< Frame draw limit exceeded.
    invalid_target,        ///< Color attachment requires color_target allocation.
    invalid_depth,         ///< Depth attachment role or extent mismatch.
    invalid_clear_depth,   ///< Depth clear must be finite and normalized.
};
using frame_validation_result = result<void, frame_errc>; ///< CPU validation only.

/// @brief Device-coordinator pass execution retaining resources through queue completion.
class pass_renderer
{
  public:
    /// @brief Construct a bounded renderer only for an idle resource coordinator.
    static resource_result<std::unique_ptr<pass_renderer>>
    try_create(resource_store& resources, pass_limits limits = {}) noexcept;
    explicit pass_renderer(resource_store& resources,
                           pass_limits limits = {}); ///< Retain store state.
    ~pass_renderer(); ///< Drain before releasing native pipelines and command storage.
    pass_renderer(const pass_renderer&) = delete;            ///< Unique coordinator ownership.
    pass_renderer& operator=(const pass_renderer&) = delete; ///< Unique pipeline identity.
    frame_validation_result
    validate_frame(const frame_plan& frame) const; ///< Simulate without submission.
    /// @brief Guard external pipeline caches against cross-thread or reentrant use.
    resource_result<void> try_access() const noexcept;
    /// @brief Validate and record sequentially on the coordinator.
    /// Each call revalidates the pinned snapshot and returns a fence only after publication.
    result<completion_token, recording_errc> try_submit(const frame_plan& frame) noexcept;
    /// @brief Invalidate a checked live pipeline without prematurely reclaiming its storage.
    resource_result<void> try_release(pipeline_handle pipeline) noexcept;
    /// @brief Query completed work and reclaim finished pipeline allocations.
    resource_result<void> try_collect() noexcept;
    /// @brief Return an executor or validation error without exposing a partial fence.
    /// The executor must join accepted work on every outcome. The renderer keeps the frame
    /// snapshot alive through recording and commit, even when callbacks replace the caller's copy.
    result<completion_token, recording_errc> try_submit(const frame_plan& frame,
                                                        recording_executor& executor,
                                                        recording_options options = {}) noexcept;
    /// @brief Reject reentry before compiling or mutating the pipeline registry.
    result<pipeline_handle, resource_errc>
    try_create_pipeline(const pipeline_description& description) noexcept;
    resource_result<recording_statistics>
    try_last_recording() const noexcept; ///< Last successful recording, coordinator only.
    resource_result<gpu_timing_statistics>
    try_gpu_timing() const noexcept; ///< Completed GPU timestamps; collect after fences complete.
  private:
    resource_result<void>
    collect(); ///< Reclaim completed storage under checked coordinator access.
    /// @brief Share pipeline admission, native compilation and publication.
    resource_result<pipeline_handle> build_pipeline(const pipeline_description& description);
    /// @brief Share checked admission between sequential and worker-backed recording.
    result<completion_token, recording_errc> try_record(const frame_plan& frame,
                                                        recording_executor* executor,
                                                        recording_options options) noexcept;
    class impl; ///< Platform-neutral registry and selected native pass backend.
    resource_errc failure_ =
        resource_errc::backend_failed; ///< Admission failure when no renderer is present.
    std::unique_ptr<impl> impl_;       ///< Coordinator-owned state.
};
} // namespace atlas::renderer
