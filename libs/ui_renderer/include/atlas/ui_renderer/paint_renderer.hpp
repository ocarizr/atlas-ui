/**
 * @file
 * @brief Ordered UI packets adapted to the generic renderer on its coordinator thread.
 */
#pragma once
#include <atlas/render_host/render_loop.hpp>
#include <atlas/renderer/passes.hpp>
#include <atlas/ui/paint_engine.hpp>

namespace atlas::ui_renderer
{
class frame_payload final
{
  public:
    explicit frame_payload(ui::paint_snapshot value) : paint(std::move(value))
    {
    } ///< Retain immutable CPU geometry across the main/render handoff.

    const ui::paint_snapshot paint; ///< Owns no thread-affine graphics objects.
}; ///< Both handoff threads may safely destroy this packet.

using paint_frames = render_host::frame_channel<frame_payload>; ///< Immutable paint handoff.

struct texture_binding
{
    std::uint64_t key;                ///< Positive application-assigned key from paint_style.
    renderer::descriptor_handle view; ///< Resident store-local SRV; never loaded here.
}; ///< Consumer owns texture/view lifetime until submission; renderer then fence-retains it.

/// @brief Borrow an ordered list combining regular UI geometry and externally prepared quads.
struct paint_list
{
    ui::layout_rect viewport;              ///< Logical projection and clip extent.
    std::span<const ui::paint_quad> quads; ///< Back-to-front painter order.
    float cosmetic_phase = 0;              ///< Shared loop phase supplied by the owner in [0, 1].
};

/// @brief Prepare one trusted pixel program for a specific material ABI and runtime key.
struct material_shader
{
    std::uint64_t key;      ///< Nonzero key copied into paint packets.
    ui::material_kind kind; ///< Select the fixed shape or texture parameter layout.
    std::string_view hlsl;  ///< Borrowed bytes defining atlas_material(float4, float2).
};

/// @brief One reflected shader scalar mapped to a stable Atlas animation channel.
struct material_parameter
{
    ui::property slot; ///< Portable material command property.
    std::string name;  ///< HLSL identifier, with a swizzle for vector lanes.
};

/// @brief Admission, input, and graphics failures observed by a UI paint coordinator.
enum class paint_errc : std::uint8_t
{
    owner,         ///< Wrong thread or reentrant operation.
    request,       ///< Invalid bounds, packet size, or shared phase.
    projection,    ///< Geometry cannot be represented by physical vertices.
    shader,        ///< Malformed, unknown, or incompatible shader identity.
    duplicate_key, ///< An immutable registered shader already owns this key.
    pipeline,      ///< Pipeline compilation, reflection, admission or retirement failed.
    material,      ///< A material value or texture binding violates the shader contract.
    binding,       ///< A texture key was duplicated, missing or invalid.
    scratch,       ///< Unable to reserve bounded CPU scratch.
    upload,        ///< Geometry upload failed before submission.
    submission     ///< Command recording or submission was rejected.
};

/// @brief A complete result or the earliest failed paint operation.
template <class T> using paint_result = result<T, paint_errc>;

/// @brief Optional bounded storage for temporary sorting and vertex projection.
/// Storage must be aligned for ordinary operator new and live until release.
class paint_scratch
{
  public:
    virtual ~paint_scratch() = default;                     ///< Destroy through the retained owner.
    virtual void* allocate(std::size_t bytes) noexcept = 0; ///< Return null on refusal.
    virtual void release(void* data) noexcept = 0;          ///< Release a successful allocation.
};

/// @brief Return the float parameters that occupy writable lanes of the selected UI material ABI.
[[nodiscard]] paint_result<std::vector<material_parameter>>
reflect_material_parameters(material_shader source);

class paint_renderer
{
  public:
    /// @brief Create reusable pipelines for the selected attachment format.
    [[nodiscard]] static paint_result<std::unique_ptr<paint_renderer>>
    create(renderer::resource_store& resources, renderer::pass_renderer& passes,
           std::shared_ptr<std::pmr::memory_resource> memory = {},
           diagnostics::services destinations = {},
           renderer::texture_format color_format = renderer::texture_format::rgba8_unorm,
           std::shared_ptr<paint_scratch> scratch = {});
    ~paint_renderer(); ///< Release pipeline handles on the creating GPU coordinator.
    paint_renderer(const paint_renderer&) = delete;            ///< Unique pipeline ownership.
    paint_renderer& operator=(const paint_renderer&) = delete; ///< Never duplicate release.
    [[nodiscard]] paint_result<void>
    register_shader(material_shader source); ///< Validate and publish a fresh immutable key.
    [[nodiscard]] paint_result<void>
    release_shader(std::uint64_t key); ///< Invalidate the key and fence-retire its pipeline.
    /// @brief Validate resident keys, batch adjacent compatible draws, upload and submit.
    [[nodiscard]] paint_result<renderer::completion_token>
    submit(const ui::paint_snapshot& snapshot, renderer::texture_handle target,
           renderer::surface_extent extent, std::span<const texture_binding> textures = {},
           renderer::recording_executor* recorder = nullptr);
    /// @brief Submit custom geometry through the same ordered quad and fence path.
    [[nodiscard]] paint_result<renderer::completion_token>
    submit_quads(paint_list list, renderer::texture_handle target, renderer::surface_extent extent,
                 std::span<const texture_binding> textures = {},
                 renderer::recording_executor* recorder = nullptr);
    [[nodiscard]] paint_result<std::size_t>
    last_draws() const; ///< Successful submitted batches, not source quad count.
    [[nodiscard]] paint_result<std::size_t>
    last_vertex_bytes() const; ///< Vertex bytes uploaded by the last successful submit.
  private:
    paint_renderer() = default;  ///< Publish through the factory only.
    class impl;                  ///< Borrowed services plus thread-affine pipeline identities.
    std::unique_ptr<impl> impl_; ///< No storage reads or private worker pool.
}; ///< Rectangular masks use outward-rounded physical scissor boundaries.
} // namespace atlas::ui_renderer
