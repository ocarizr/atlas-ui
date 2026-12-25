/** @file @brief CPU-only adapter scratch prepared before graphics mutation. */
#pragma once
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <map>
#include <vector>

namespace atlas::ui_renderer::detail
{
/// @brief Checked fixed-size storage for trivial upload data, reclaimed on all exits.
template <class T> class scratch_array
{
    static_assert(std::is_trivially_copyable_v<T> && alignof(T) <= alignof(std::max_align_t));
    paint_scratch* owner_; ///< Optional caller-selected scratch arena.
    T* data_ = nullptr;    ///< At most one admitted allocation.

  public:
    explicit scratch_array(paint_scratch* owner) noexcept : owner_{owner}
    {
    } ///< Start empty.

    scratch_array(const scratch_array&) = delete;            ///< Unique allocation.
    scratch_array& operator=(const scratch_array&) = delete; ///< No duplicated releases.

    ~scratch_array()
    {
        if (data_ && owner_)
        {
            owner_->release(data_);
        }
        else
        {
            ::operator delete(data_);
        }
    } ///< Return memory after validation, rejection, or submission.

    /// @brief Counts are bounded by paint packet validation before allocation.
    bool reserve(std::size_t count) noexcept
    {
        if (!count)
        {
            return true;
        }

        const auto bytes = count * sizeof(T);
        data_ =
            static_cast<T*>(owner_ ? owner_->allocate(bytes) : ::operator new(bytes, std::nothrow));
        return data_ != nullptr;
    }

    T* data() noexcept
    {
        return data_;
    } ///< Borrow while the owner remains alive.
};

struct draw_preparation
{
    explicit draw_preparation(paint_scratch* scratch) : vertices(scratch)
    {
    } ///< Construct empty scratch before admission.

    scratch_array<renderer::vertex> vertices; ///< Temporary space for all visible vertices.
    std::size_t count = 0;                    ///< Number of initialized entries.
    renderer::pass_description pass;          ///< Ordered compatible adjacent batches.
}; ///< Local resources are released after submit or validation failure.

/// @brief Pipeline identities used during ordered draw preparation.
struct custom_pipeline
{
    ui::material_kind kind;             ///< Parameter schema validated at registration.
    renderer::pipeline_handle pipeline; ///< Immutable shader with the shared UI vertex stage.
    bool managed = false;               ///< Lifetime follows submitted material packets.
};

using custom_pipelines = std::pmr::map<std::uint64_t, custom_pipeline>; ///< Owned by the adapter.

/// @brief Pipeline identities used during ordered draw preparation.
struct paint_pipelines
{
    renderer::pipeline_handle solid;            ///< Ordinary filled geometry.
    renderer::pipeline_handle textured;         ///< Ordinary sampled geometry.
    renderer::pipeline_handle texture_material; ///< Material-controlled texture sampling.
    renderer::pipeline_handle shape_material;   ///< Analytic SDF coverage.
    const custom_pipelines& custom;             ///< Borrowed live shader bindings.
};

paint_result<void> prepare_draws(paint_list list, renderer::texture_handle target,
                                 renderer::surface_extent extent,
                                 std::span<const texture_binding> textures,
                                 const paint_pipelines& pipelines, paint_scratch* memory,
                                 draw_preparation& output); ///< No GPU or file access.
} // namespace atlas::ui_renderer::detail
