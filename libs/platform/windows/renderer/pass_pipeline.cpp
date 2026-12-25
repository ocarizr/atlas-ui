/** @file @brief Fixed-ABI colored/textured graphics pipelines and explicit blend/depth state. */
#include "native_passes.hpp"
#include "native_resources.hpp"
#include <cstddef>
#include <type_traits>

namespace atlas::renderer::detail
{
namespace
{
/// @brief Generic vertex/color/UV program shared by 2D and 3D primitive packets.
constexpr std::string_view builtin_shader = R"(
cbuffer draw_constants : register(b0) { row_major float4x4 transform; float4 tint; };
Texture2D<float4> image : register(t0);
SamplerState image_sampler : register(s0);
struct vertex_input { float3 position : POSITION; float4 color : COLOR; float2 uv : TEXCOORD; };
struct vertex_output { float4 position : SV_Position; float4 color : COLOR; float2 uv : TEXCOORD; };
vertex_output vertex_main(vertex_input input) {
    vertex_output output;
    output.position = mul(float4(input.position,1),transform);
    output.color = input.color*tint; output.uv = input.uv; return output;
}
float4 pixel_main(vertex_output input) : SV_Target { return input.color; }
float4 textured_main(vertex_output input) : SV_Target { return image.Sample(image_sampler,input.uv)*input.color; }
float4 coverage_main(vertex_output input) : SV_Target {
    return float4(input.color.rgb, input.color.a * image.Sample(image_sampler, input.uv).r);
}
float4 coverage_premultiplied_main(vertex_output input) : SV_Target {
    float4 color = coverage_main(input);
    return float4(color.rgb * color.a, color.a);
}
)";

/// @brief Match texture and mask builtins to their alpha conventions.
std::string_view pixel_entry(const pipeline_description& pipeline)
{
    switch (pipeline.program)
    {
        case shader_program::custom:
            return pipeline.pixel_entry;
        case shader_program::textured:
            return "textured_main";
        case shader_program::coverage:
            return pipeline.blend == blend_mode::premultiplied_alpha ? "coverage_premultiplied_main"
                                                                     : "coverage_main";
        default:
            return "pixel_main";
    }
}

/// @brief Declare a stable root ABI instead of exposing native descriptors in public headers.
com_ptr<ID3D12RootSignature> root_signature(native_device& context,
                                            const pipeline_description& pipeline)
{
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameters[3]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[0].Constants = {0, 0, 20};
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable = {1, &range};
    parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[2].Constants = {1, 0, 16};
    parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter =
        pipeline.linear_sampling ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC description{
        pipeline.pixel_parameters ? 3u : 2u, parameters, 1, &sampler,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    com_ptr<ID3DBlob> bytes, errors;
    if (FAILED(D3D12SerializeRootSignature(&description, D3D_ROOT_SIGNATURE_VERSION_1, &bytes,
                                           &errors)))
    {
        return {};
    }

    com_ptr<ID3D12RootSignature> root;
    if (FAILED(context.gpu->CreateRootSignature(0, bytes->GetBufferPointer(),
                                                bytes->GetBufferSize(), IID_PPV_ARGS(&root))))
    {
        return {};
    }

    return root;
}
} // namespace

/// @brief Compile and create a complete PSO before admitting it to the public registry.
pipeline_result create_pass_pipeline(native_device& context,
                                     const pipeline_description& description)
{
    const bool custom = description.program == shader_program::custom;
    const std::string_view source = custom ? std::string_view{description.source} : builtin_shader;
    const bool custom_vertex = custom && !description.builtin_vertex;
    const auto vertex_code =
        compile_pass_shader({custom_vertex ? source : builtin_shader,
                             custom_vertex ? description.vertex_entry : "vertex_main", false});
    if (const auto* error = vertex_code.error_if())
    {
        return pipeline_result::failure(*error);
    }

    const auto pixel_code =
        compile_pass_shader({source, pixel_entry(description), true, description.pixel_parameters});
    if (const auto* error = pixel_code.error_if())
    {
        return pipeline_result::failure(*error);
    }

    const auto& vertex_shader = *vertex_code.value_if();
    const auto& pixel_shader = *pixel_code.value_if();
    if (!valid_pixel_resources(pixel_shader, description.pixel_resources))
    {
        return pipeline_result::failure(resource_errc::invalid_shader_interface);
    }

    auto output = std::make_shared<native_pipeline>();
    output->textured = pixel_shader.textured;
    output->pixel_parameters = description.pixel_parameters;
    output->root = root_signature(context, description);
    if (!output->root)
    {
        return pipeline_result::failure(resource_errc::backend_failed);
    }

    static_assert(std::is_standard_layout_v<vertex> && sizeof(vertex) == 36);
    const D3D12_INPUT_ELEMENT_DESC elements[]{
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
         static_cast<UINT>(offsetof(vertex, position)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,
         0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, static_cast<UINT>(offsetof(vertex, color)),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, static_cast<UINT>(offsetof(vertex, uv)),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline{};
    pipeline.pRootSignature = output->root.Get();
    pipeline.VS = {vertex_shader.code->GetBufferPointer(), vertex_shader.code->GetBufferSize()};
    pipeline.PS = {pixel_shader.code->GetBufferPointer(), pixel_shader.code->GetBufferSize()};
    pipeline.InputLayout = {elements, static_cast<UINT>(std::size(elements))};
    auto& blend = pipeline.BlendState.RenderTarget[0];
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    blend.BlendEnable = description.blend != blend_mode::opaque;
    blend.SrcBlend =
        description.blend == blend_mode::straight_alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_ONE;
    blend.DestBlend =
        description.blend == blend_mode::opaque ? D3D12_BLEND_ZERO : D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlendAlpha = blend.DestBlend;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    pipeline.SampleMask = UINT_MAX;
    pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pipeline.RasterizerState.DepthClipEnable = TRUE;
    pipeline.DepthStencilState.DepthEnable = description.depth != depth_mode::disabled;
    pipeline.DepthStencilState.DepthWriteMask = description.depth == depth_mode::read_write
                                                    ? D3D12_DEPTH_WRITE_MASK_ALL
                                                    : D3D12_DEPTH_WRITE_MASK_ZERO;
    pipeline.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pipeline.DSVFormat =
        description.depth == depth_mode::disabled ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_D32_FLOAT;
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = native_format(description.color_format);
    pipeline.SampleDesc.Count = 1;
    if (FAILED(context.gpu->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(&output->state))))
    {
        return pipeline_result::failure(resource_errc::backend_failed);
    }

    return pipeline_result::success(std::shared_ptr<gpu_pipeline>{std::move(output)});
}
} // namespace atlas::renderer::detail
