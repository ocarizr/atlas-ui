/**
 * @file
 * @brief Typed GPU resources, bounded transfers and fence-based retirement.
 */
#pragma once
#include <atlas/renderer/renderer.hpp>
#include <atlas/result/result.hpp>
#include <cstddef>
#include <span>
#include <stop_token>
#include <variant>

namespace atlas::renderer
{
/// @brief Distinct compile-time identity for GPU buffers.
struct buffer_tag;
/// @brief Distinct compile-time identity for GPU textures.
struct texture_tag;
/// @brief Distinct compile-time identity for shader-resource descriptors.
struct descriptor_tag;

/// @brief Opaque store-local identity; stale generations and foreign owners are rejected.
template <class Tag> struct resource_handle
{
    std::uint64_t owner = 0;      ///< Resource-store provenance.
    std::uint32_t index = 0;      ///< Internal slot, not a native descriptor address.
    std::uint64_t generation = 0; ///< Slot lifetime, advanced only after safe reclamation.
    bool operator==(const resource_handle&) const = default; ///< Compare complete identity.
};

using buffer_handle = resource_handle<buffer_tag>;         ///< Typed GPU buffer identity.
using texture_handle = resource_handle<texture_tag>;       ///< Typed 2D texture identity.
using descriptor_handle = resource_handle<descriptor_tag>; ///< Typed texture SRV identity.

/// @brief Borrowed full payload; copied before upload returns, in caller order.
struct resource_upload
{
    std::variant<buffer_handle, texture_handle> destination; ///< Store-local target.
    std::span<const std::byte> bytes; ///< Exact tight payload, including all texture mips.
};

/// @brief Device-wide queue completion value; unrelated to CPU job completion.
struct completion_token
{
    std::uint64_t owner = 0; ///< Creating graphics-device identity.
    std::uint64_t value = 0; ///< Monotonic direct-queue fence value.
};
/// @brief Explicit scheduled resource state on the single queue.
enum class resource_state : std::uint8_t
{
    /// @brief Resource is scheduled as an upload destination.
    copy_destination,
    /// @brief Resource is scheduled for generic buffer or texture shader reads.
    shader_read,
    /// @brief Resource is scheduled as a copy source.
    copy_source,
    render_target, ///< Color attachment write state.
    depth_write    ///< Depth attachment read/write state.
};

/// @brief Texture allocation capabilities fixed at creation.
enum class texture_role : std::uint8_t
{
    sampled,      ///< RGBA8 shader input.
    color_target, ///< RGBA8 render output, also sampleable.
    depth_target  ///< D32 depth output, not sampleable.
};

/// @brief Byte-addressed default-heap GPU buffer, fully initialized by one exact upload.
struct buffer_description
{
    std::size_t size = 0;  ///< Requested byte count, excluding native allocation alignment.
    void validate() const; ///< Reject empty resources.
};

/// @brief Texel storage and transfer function used by shader views and attachments.
enum class texture_format : std::uint8_t
{
    automatic,   ///< RGBA8 UNORM for color and D32 float for depth.
    rgba8_unorm, ///< Linear RGBA8.
    rgba8_srgb,  ///< sRGB RGB channels, linear alpha.
    r8_unorm,    ///< Linear red channel, suitable for coverage atlases.
    d32_float    ///< IEEE float depth.
};

/// @brief 2D allocation with a contiguous mip chain starting at the base extent.
struct texture_description
{
    std::uint32_t width = 0;                           ///< Pixel width in [1, 16384].
    std::uint32_t height = 0;                          ///< Pixel height in [1, 16384].
    texture_role role = texture_role::sampled;         ///< Immutable attachment capability.
    texture_format format = texture_format::automatic; ///< Defaults follow the resource role.
    std::uint16_t mip_levels = 1; ///< Sampled textures may include more than one level.
    void validate() const;        ///< Check extent, format/role compatibility and chain length.
    texture_format resolved_format() const noexcept; ///< Resolve the role-dependent default.
    std::size_t payload_size() const; ///< Tight bytes across all mip levels, after validation.
};

/// @brief Hard admission limits include retired allocations and in-flight transfer staging.
struct resource_limits
{
    std::uint32_t max_resources = 256;   ///< Shared buffer/texture slots.
    std::uint32_t max_descriptors = 256; ///< Shader-visible texture SRV slots.
    std::uint32_t max_transfers = 8;     ///< Pending copy/transition command batches.
    std::uint64_t max_allocation_bytes =
        256ULL * 1024 * 1024; ///< Sum of aligned resource allocation requirements.
    std::uint64_t max_staging_bytes =
        16ULL * 1024 * 1024; ///< Retained upload ring capacity, including placement padding.
    void validate() const;   ///< Reject empty capacities and unrepresentable configurations.
};

/// @brief Snapshot separates logical payload, charged allocation ranges and allocator-reserved
/// heaps.
struct resource_statistics
{
    std::size_t live_resources = 0;      ///< Live buffer/texture handles.
    std::size_t retired_resources = 0;   ///< Invalidated handles still retaining allocations.
    std::size_t live_descriptors = 0;    ///< Live SRV handles.
    std::size_t retired_descriptors = 0; ///< SRV slots waiting for GPU completion.
    std::uint64_t allocation_bytes =
        0; ///< Charged aligned allocation ranges, including retired resources.
    std::uint64_t staging_bytes = 0;   ///< Occupied upload ring ranges, including batch padding.
    std::size_t pending_transfers = 0; ///< Retained command allocators/lists and optional staging.
    std::uint64_t reserved_heap_bytes =
        0; ///< Device-wide D3D12MA heap reservation; not the admission quota.
    std::uint64_t staging_allocations = 0; ///< Cumulative upload ring allocations (zero or one).
    std::uint64_t upload_submissions = 0;  ///< Cumulative accepted upload batches.
};

/// @brief A nonblocking collection request cannot advance past an unobserved fence.
enum class collection_errc : std::uint8_t
{
    invalid_token, ///< Foreign, malformed or unissued point.
    pending        ///< The GPU has not completed this point.
};
using collection_result = result<void, collection_errc>; ///< Completion-gated reclamation.

/// @brief SDK-free resource registry; all calls/destruction belong to the device coordinator.
class resource_store
{
  public:
    explicit resource_store(device& graphics,
                            resource_limits limits = {}); ///< Inherit PMR and diagnostics; retain
                                                          ///< native device lifetime.
    ~resource_store(); ///< Drain before releasing any live or retired allocations/descriptors.
    resource_store(const resource_store&) = delete; ///< One coordinator owns each registry.
    resource_store& operator=(const resource_store&) = delete; ///< Registry identity is unique.
    buffer_handle
    create_buffer(buffer_description description); ///< Allocate a fresh uninitialized buffer.
    texture_handle
    create_texture(texture_description
                       description); ///< Allocate an uninitialized texture with the selected role.
    descriptor_handle
    create_view(texture_handle texture); ///< Allocate a texture SRV retaining its resource.
    completion_token upload(
        buffer_handle buffer,
        std::span<const std::byte> bytes); ///< Snapshot an exact payload into retained GPU staging.
    completion_token upload(texture_handle texture,
                            std::span<const std::byte> bytes); ///< Upload all mips in level order.
    completion_token upload(std::span<const resource_upload> requests,
                            std::stop_token cancellation = {}); ///< Atomic bounded batch; duplicate
                                                                ///< targets and empty batches fail.
    completion_token
    transition(buffer_handle buffer,
               resource_state target); ///< Schedule an explicit resource-state transition.
    completion_token
    transition(texture_handle texture,
               resource_state target); ///< Schedule an explicit resource-state transition.
    void mark_used(buffer_handle buffer,
                   completion_token after); ///< Extend lifetime through a known device submission.
    void mark_used(texture_handle texture,
                   completion_token after); ///< Extend lifetime through a known device submission.
    void mark_used(descriptor_handle descriptor,
                   completion_token after); ///< Extend both view and underlying texture lifetime.
    void release(buffer_handle buffer,
                 completion_token after =
                     {}); ///< Invalidate immediately; reclaim only after GPU completion.
    void
    release(texture_handle texture,
            completion_token after = {}); ///< Views keep retired texture slots/allocations alive.
    void release(descriptor_handle descriptor,
                 completion_token after = {}); ///< Invalidate immediately; defer descriptor reuse.
    bool ready(buffer_handle buffer) const; ///< Whether a full initialization upload has completed.
    bool ready(texture_handle texture)
        const; ///< Whether an initialization upload or stored pass has completed.
    resource_state
    state(buffer_handle buffer) const; ///< Query scheduled state, not GPU completion.
    resource_state
    state(texture_handle texture) const;          ///< Query scheduled state, not GPU completion.
    bool completed(completion_token token) const; ///< Nonblocking fence observation.
    void
    wait(completion_token token); ///< Bounded coordinator-only wait, then reclaim completed work.
    collection_result try_collect(completion_token token); ///< Collect only after this GPU point.
    void collect(); ///< Reclaim completed staging, retired views and unreferenced retired resources
                    ///< without waiting.
    std::vector<std::byte> readback(
        buffer_handle buffer); ///< Blocking diagnostic exact-byte readback of initialized data.
    std::vector<std::byte> readback(texture_handle texture,
                                    std::uint16_t mip = 0); ///< Tight stored bytes of one mip.
    resource_statistics
    statistics() const; ///< Observe bounded occupancy and native heap reservation.
  private:
    friend class pass_renderer;        ///< Pass execution shares the resource lifetime registry.
    friend class presentation_surface; ///< Presentation protects source resources through its
                                       ///< fence.
    class impl;                        ///< Private registry and selected transfer backend.
    std::shared_ptr<impl> impl_;       ///< Shared coordinator state retained by pass execution.
};
} // namespace atlas::renderer
