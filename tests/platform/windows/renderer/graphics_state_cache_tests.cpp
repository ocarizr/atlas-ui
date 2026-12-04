/** @file @brief Observe actual binding calls without emulating a D3D12 command list. */
#include "graphics_state_cache.hpp"
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
namespace
{
/// @brief A narrow command sink counts only the calls made by the production binder.
struct binding_calls
{
    unsigned topology = 0, pipeline = 0, root = 0, transform = 0, tint = 0,
             pixel = 0;                                            ///< Root/state calls.
    unsigned texture = 0, viewport = 0, scissor = 0, vertices = 0; ///< Input/raster calls.

    // The sink deliberately matches the native command-list API used by the production template.
    // NOLINTBEGIN(readability-identifier-naming)
    /// @brief Count triangle topology establishment.
    void IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY)
    {
        ++topology;
    }

    /// @brief Count pipeline state changes.
    void SetPipelineState(ID3D12PipelineState*)
    {
        ++pipeline;
    }

    /// @brief Count root ABI changes.
    void SetGraphicsRootSignature(ID3D12RootSignature*)
    {
        ++root;
    }

    /// @brief Distinguish the three constant payload setters.
    void SetGraphicsRoot32BitConstants(UINT slot, UINT, const void*, UINT offset)
    {
        if (slot == 2)
        {
            ++pixel;
        }
        else if (offset == 16)
        {
            ++tint;
        }
        else
        {
            ++transform;
        }
    }

    /// @brief Count texture table changes.
    void SetGraphicsRootDescriptorTable(UINT, D3D12_GPU_DESCRIPTOR_HANDLE)
    {
        ++texture;
    }

    /// @brief Count viewport changes.
    void RSSetViewports(UINT, const D3D12_VIEWPORT*)
    {
        ++viewport;
    }

    /// @brief Count scissor changes.
    void RSSetScissorRects(UINT, const D3D12_RECT*)
    {
        ++scissor;
    }

    /// @brief Count vertex input changes.
    void IASetVertexBuffers(UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*)
    {
        ++vertices;
    }

    // NOLINTEND(readability-identifier-naming)

    /// @brief Total all emitted setters to detect unrelated side effects.
    unsigned total() const
    {
        return topology + pipeline + root + transform + tint + pixel + texture + viewport +
               scissor + vertices;
    }
};

/// @brief Opaque identities are compared only, never dereferenced by the binder or sink.
detail::graphics_draw_state state()
{
    detail::graphics_draw_state result;
    result.pipeline = reinterpret_cast<ID3D12PipelineState*>(1);
    result.root = reinterpret_cast<ID3D12RootSignature*>(1);
    result.texture = D3D12_GPU_DESCRIPTOR_HANDLE{64};
    result.pixel = std::array<float, 16>{};
    result.viewport = {0, 0, 16, 16, 0, 1};
    result.scissor = {0, 0, 16, 16};
    result.vertices = {128, 96, 32};
    return result;
}
} // namespace

/// @brief Repeated identical packets eliminate all redundant setters.
TEST(graphics_state_cache_test, repeated_draw_emits_each_binding_once)
{
    detail::graphics_state_cache cache;
    binding_calls calls;
    const auto draw = state();
    for (unsigned index = 0; index < 100; ++index)
    {
        cache.bind(calls, draw);
    }

    EXPECT_EQ(calls.topology, 1U);
    EXPECT_EQ(calls.pipeline, 1U);
    EXPECT_EQ(calls.root, 1U);
    EXPECT_EQ(calls.transform, 1U);
    EXPECT_EQ(calls.tint, 1U);
    EXPECT_EQ(calls.pixel, 1U);
    EXPECT_EQ(calls.texture, 1U);
    EXPECT_EQ(calls.viewport, 1U);
    EXPECT_EQ(calls.scissor, 1U);
    EXPECT_EQ(calls.vertices, 1U);
}

/// @brief Root changes invalidate arguments while preserving unrelated graphics state.
TEST(graphics_state_cache_test,
     root_change_rebinds_identical_arguments_including_return_to_old_root)
{
    detail::graphics_state_cache cache;
    binding_calls calls;
    auto draw = state();
    cache.bind(calls, draw);
    draw.root = reinterpret_cast<ID3D12RootSignature*>(2);
    cache.bind(calls, draw);
    draw.root = state().root;
    cache.bind(calls, draw);
    EXPECT_EQ(calls.root, 3U);
    EXPECT_EQ(calls.transform, 3U);
    EXPECT_EQ(calls.tint, 3U);
    EXPECT_EQ(calls.pixel, 3U);
    EXPECT_EQ(calls.texture, 3U);
    EXPECT_EQ(calls.pipeline, 1U);
    EXPECT_EQ(calls.viewport, 1U);
    EXPECT_EQ(calls.scissor, 1U);
    EXPECT_EQ(calls.vertices, 1U);
}

/// @brief Changing a pipeline does not invalidate arguments when the root ABI is unchanged.
TEST(graphics_state_cache_test, pipeline_change_with_shared_root_preserves_arguments)
{
    detail::graphics_state_cache cache;
    binding_calls calls;
    auto draw = state();
    cache.bind(calls, draw);
    draw.pipeline = reinterpret_cast<ID3D12PipelineState*>(2);
    cache.bind(calls, draw);
    EXPECT_EQ(calls.pipeline, 2U);
    EXPECT_EQ(calls.root, 1U);
    EXPECT_EQ(calls.transform, 1U);
    EXPECT_EQ(calls.texture, 1U);
}

/// @brief New lists and reset lists must establish complete state independently.
TEST(graphics_state_cache_test, reset_and_independent_contexts_start_with_unknown_bindings)
{
    detail::graphics_state_cache first, second;
    binding_calls calls;
    const auto draw = state();
    first.bind(calls, draw);
    second.bind(calls, draw);
    first = {};
    first.bind(calls, draw);
    EXPECT_EQ(calls.pipeline, 3U);
    EXPECT_EQ(calls.root, 3U);
    EXPECT_EQ(calls.transform, 3U);
    EXPECT_EQ(calls.texture, 3U);
    EXPECT_EQ(calls.vertices, 3U);
}

/// @brief Each field must invalidate only its own native binding.
struct binding_change
{
    const char* name;                             ///< Readable parameter name.
    void (*change)(detail::graphics_draw_state&); ///< Mutation of one resolved field.
    unsigned binding_calls::* counter;            ///< Expected setter to be emitted again.
};

/// @brief Independent mutations cover every native input/raster field.
class graphics_binding_change_test : public ::testing::TestWithParam<binding_change>
{
};

/// @brief A changed field emits exactly one additional setter, then becomes reusable.
TEST_P(graphics_binding_change_test, emits_only_changed_binding)
{
    detail::graphics_state_cache cache;
    binding_calls calls;
    auto draw = state();
    cache.bind(calls, draw);
    GetParam().change(draw);
    cache.bind(calls, draw);
    cache.bind(calls, draw);
    EXPECT_EQ(calls.*GetParam().counter, 2U);
    EXPECT_EQ(calls.total(), 11U);
}

/// @brief Boundary mutations include final array elements and all descriptor fields.
const std::array changes{binding_change{"transform",
                                        [](auto& d)
                                        {
                                            d.transform[15] = 1;
                                        },
                                        &binding_calls::transform},
                         binding_change{"signed_zero",
                                        [](auto& d)
                                        {
                                            d.tint[0] = -0.0F;
                                        },
                                        &binding_calls::tint},
                         binding_change{"pixel",
                                        [](auto& d)
                                        {
                                            (*d.pixel)[15] = 1;
                                        },
                                        &binding_calls::pixel},
                         binding_change{"texture",
                                        [](auto& d)
                                        {
                                            d.texture->ptr++;
                                        },
                                        &binding_calls::texture},
                         binding_change{"viewport_x",
                                        [](auto& d)
                                        {
                                            d.viewport.TopLeftX++;
                                        },
                                        &binding_calls::viewport},
                         binding_change{"viewport_y",
                                        [](auto& d)
                                        {
                                            d.viewport.TopLeftY++;
                                        },
                                        &binding_calls::viewport},
                         binding_change{"viewport_width",
                                        [](auto& d)
                                        {
                                            d.viewport.Width++;
                                        },
                                        &binding_calls::viewport},
                         binding_change{"viewport_height",
                                        [](auto& d)
                                        {
                                            d.viewport.Height++;
                                        },
                                        &binding_calls::viewport},
                         binding_change{"min_depth",
                                        [](auto& d)
                                        {
                                            d.viewport.MinDepth = 0.5F;
                                        },
                                        &binding_calls::viewport},
                         binding_change{"max_depth",
                                        [](auto& d)
                                        {
                                            d.viewport.MaxDepth = 0.5F;
                                        },
                                        &binding_calls::viewport},
                         binding_change{"scissor_left",
                                        [](auto& d)
                                        {
                                            d.scissor.left++;
                                        },
                                        &binding_calls::scissor},
                         binding_change{"scissor_top",
                                        [](auto& d)
                                        {
                                            d.scissor.top++;
                                        },
                                        &binding_calls::scissor},
                         binding_change{"scissor_right",
                                        [](auto& d)
                                        {
                                            d.scissor.right++;
                                        },
                                        &binding_calls::scissor},
                         binding_change{"scissor_bottom",
                                        [](auto& d)
                                        {
                                            d.scissor.bottom++;
                                        },
                                        &binding_calls::scissor},
                         binding_change{"vertex_address",
                                        [](auto& d)
                                        {
                                            d.vertices.BufferLocation++;
                                        },
                                        &binding_calls::vertices},
                         binding_change{"vertex_size",
                                        [](auto& d)
                                        {
                                            d.vertices.SizeInBytes++;
                                        },
                                        &binding_calls::vertices},
                         binding_change{"vertex_stride",
                                        [](auto& d)
                                        {
                                            d.vertices.StrideInBytes++;
                                        },
                                        &binding_calls::vertices}};

INSTANTIATE_TEST_SUITE_P(fields, graphics_binding_change_test, ::testing::ValuesIn(changes),
                         [](const auto& info)
                         {
                             return info.param.name;
                         });

/// @brief Missing optional bindings emit no setters and cannot preserve stale root arguments.
TEST(graphics_state_cache_test,
     absent_optional_arguments_are_not_bound_and_cannot_survive_root_changes)
{
    detail::graphics_state_cache cache;
    binding_calls calls;
    auto draw = state();
    cache.bind(calls, draw);
    draw.root = reinterpret_cast<ID3D12RootSignature*>(2);
    draw.pixel.reset();
    draw.texture.reset();
    cache.bind(calls, draw);
    EXPECT_EQ(calls.texture, 1U);
    EXPECT_EQ(calls.pixel, 1U);
    draw.pixel = state().pixel;
    draw.texture = state().texture;
    cache.bind(calls, draw);
    EXPECT_EQ(calls.texture, 2U);
    EXPECT_EQ(calls.pixel, 2U);
    EXPECT_EQ(calls.root, 2U);
}
} // namespace atlas::renderer::tests
