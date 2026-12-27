/** @file @brief Experimental rectangle-instance shader and native input layout. */
#include "study.hpp"

namespace atlas::renderer::benchmarks
{
/// @brief Use production pipelines for expanded/indexed geometry and a private instance PSO.
std::shared_ptr<native_pipeline> make_pipeline(native_device& device, scenario shape,
                                               bool instances)
{
    pipeline_description description;
    description.program = shape.textured ? shader_program::textured : shader_program::colored;
    description.blend = blend_mode::straight_alpha;
    description.depth = shape.depth ? depth_mode::read_write : depth_mode::disabled;
    const auto created = create_pass_pipeline(device, description);
    if (!created.has_value())
    {
        return {};
    }

    auto output = std::static_pointer_cast<native_pipeline>(*created.value_if());
    if (!output)
    {
        return {};
    }

    if (!instances)
    {
        return output;
    }

    // This ABI is deliberately local to the experiment, not added to generic draw packets.
    constexpr std::string_view source = R"(
struct input_data { float3 origin : POSITION; float4 color : COLOR; float2 extent : TEXCOORD; };
struct output_data { float4 position : SV_Position; float4 color : COLOR; float2 uv : TEXCOORD; };
Texture2D<float4> image : register(t0);
SamplerState image_sampler : register(s0);
output_data vertex_main(input_data input, uint vertex_id : SV_VertexID) {
    const float2 corners[6] = {float2(0,0),float2(1,0),float2(0,1),
                               float2(0,1),float2(1,0),float2(1,1)};
    output_data output;
    output.uv = corners[vertex_id];
    output.position = float4(input.origin.xy + output.uv * input.extent, input.origin.z, 1);
    output.color = input.color;
    return output;
}
float4 pixel_main(output_data input) : SV_Target { return input.color; }
float4 textured_main(output_data input) : SV_Target {
    return image.Sample(image_sampler,input.uv)*input.color;
}
)";
    const auto vertex_code = compile_pass_shader({source, "vertex_main", false});
    const auto pixel_code =
        compile_pass_shader({source, shape.textured ? "textured_main" : "pixel_main", true});
    if (!vertex_code.has_value() || !pixel_code.has_value())
    {
        return {};
    }

    const auto& vs = *vertex_code.value_if();
    const auto& ps = *pixel_code.value_if();
    if (!vs.code || !ps.code)
    {
        return {};
    }

    const D3D12_INPUT_ELEMENT_DESC elements[]{{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                                               D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
                                              {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12,
                                               D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
                                              {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 28,
                                               D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline{};
    pipeline.pRootSignature = output->root.Get();
    pipeline.VS = {vs.code->GetBufferPointer(), vs.code->GetBufferSize()};
    pipeline.PS = {ps.code->GetBufferPointer(), ps.code->GetBufferSize()};
    pipeline.InputLayout = {elements, static_cast<UINT>(std::size(elements))};
    auto& blend = pipeline.BlendState.RenderTarget[0];
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    pipeline.SampleMask = UINT_MAX;
    pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pipeline.RasterizerState.DepthClipEnable = TRUE;
    pipeline.DepthStencilState.DepthEnable = shape.depth;
    pipeline.DepthStencilState.DepthWriteMask =
        shape.depth ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    pipeline.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pipeline.DSVFormat = shape.depth ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_UNKNOWN;
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pipeline.SampleDesc.Count = 1;
    if (FAILED(device.gpu->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(&output->state))))
    {
        return {};
    }

    return output;
}
} // namespace atlas::renderer::benchmarks
