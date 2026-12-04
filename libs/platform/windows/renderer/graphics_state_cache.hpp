/** @file @brief Command-list-local graphics bindings, independent of resource transitions. */
#pragma once
#include "windows_graphics.hpp"
#include <array>
#include <bit>
#include <cstdint>
#include <optional>

namespace atlas::renderer::detail
{
/// @brief Fully resolved state for one ordered draw; no resource ownership is transferred.
struct graphics_draw_state
{
    ID3D12PipelineState* pipeline = nullptr;    ///< Immutable pipeline identity.
    ID3D12RootSignature* root = nullptr;        ///< Native object identity, not layout equality.
    std::array<float, 16> transform{};          ///< Vertex matrix at b0.
    std::array<float, 4> tint{};                ///< Vertex tint at b0.
    std::optional<std::array<float, 16>> pixel; ///< Optional pixel b1 constants.
    std::optional<D3D12_GPU_DESCRIPTOR_HANDLE> texture; ///< Optional pixel t0 table.
    D3D12_VIEWPORT viewport{};           ///< Resolved viewport including depth range.
    D3D12_RECT scissor{};                ///< Resolved clip rectangle.
    D3D12_VERTEX_BUFFER_VIEW vertices{}; ///< Resolved vertex input.
};

/** @brief Exclusively owned by one recording context; reset with its command list.
 * Assign a fresh cache after command-list reset. The descriptor heap must remain fixed,
 * and all cached graphics setters must go through bind() until the next reset.
 * Pipeline/root pointers are borrowed identities; the caller retains their ownership.
 */
class graphics_state_cache
{
  public:
    /** @brief Bind validated draw state without changing order or resource transitions.
     * A different root object invalidates all required root arguments, even if its layout
     * matches. Absent optional arguments emit no native unbind and forget their cached values.
     */
    template <typename Commands> void bind(Commands& commands, const graphics_draw_state& draw)
    {
        if (!valid_)
        {
            commands.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        }

        if (!valid_ || previous_.pipeline != draw.pipeline)
        {
            commands.SetPipelineState(draw.pipeline);
        }

        const bool root_changed = !valid_ || previous_.root != draw.root;
        if (root_changed)
        {
            commands.SetGraphicsRootSignature(draw.root);
        }

        if (root_changed || !same_bits(previous_.transform, draw.transform))
        {
            commands.SetGraphicsRoot32BitConstants(0, 16, draw.transform.data(), 0);
        }

        if (root_changed || !same_bits(previous_.tint, draw.tint))
        {
            commands.SetGraphicsRoot32BitConstants(0, 4, draw.tint.data(), 16);
        }

        if (draw.pixel &&
            (root_changed || !previous_.pixel || !same_bits(*previous_.pixel, *draw.pixel)))
        {
            commands.SetGraphicsRoot32BitConstants(2, 16, draw.pixel->data(), 0);
        }

        if (draw.texture &&
            (root_changed || !previous_.texture || previous_.texture->ptr != draw.texture->ptr))
        {
            commands.SetGraphicsRootDescriptorTable(1, *draw.texture);
        }

        const auto& viewport = previous_.viewport;
        const auto& next_viewport = draw.viewport;
        if (!valid_ || viewport.TopLeftX != next_viewport.TopLeftX ||
            viewport.TopLeftY != next_viewport.TopLeftY || viewport.Width != next_viewport.Width ||
            viewport.Height != next_viewport.Height ||
            viewport.MinDepth != next_viewport.MinDepth ||
            viewport.MaxDepth != next_viewport.MaxDepth)
        {
            commands.RSSetViewports(1, &draw.viewport);
        }

        const auto& scissor = previous_.scissor;
        const auto& next_scissor = draw.scissor;
        if (!valid_ || scissor.left != next_scissor.left || scissor.top != next_scissor.top ||
            scissor.right != next_scissor.right || scissor.bottom != next_scissor.bottom)
        {
            commands.RSSetScissorRects(1, &draw.scissor);
        }

        const auto& vertices = previous_.vertices;
        const auto& next_vertices = draw.vertices;
        if (!valid_ || vertices.BufferLocation != next_vertices.BufferLocation ||
            vertices.SizeInBytes != next_vertices.SizeInBytes ||
            vertices.StrideInBytes != next_vertices.StrideInBytes)
        {
            commands.IASetVertexBuffers(0, 1, &draw.vertices);
        }

        previous_ = draw;
        valid_ = true;
    }

  private:
    /// @brief Root constants are DWORD payloads, including signed zero and NaN representations.
    template <std::size_t Size>
    static bool same_bits(const std::array<float, Size>& a, const std::array<float, Size>& b)
    {
        using payload = std::array<std::uint32_t, Size>; ///< Exact root DWORD representation.
        return std::bit_cast<payload>(a) == std::bit_cast<payload>(b);
    }

    graphics_draw_state previous_; ///< Last requested draw; absent optional values are forgotten.
    bool valid_ = false;           ///< A fresh/reset list has no inherited graphics state.
};
} // namespace atlas::renderer::detail
