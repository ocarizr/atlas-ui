/** @file @brief In-memory DXC compilation and fixed resource-binding ABI validation. */
#include "native_passes.hpp"
#include <d3d12shader.h>

namespace atlas::renderer::detail
{
namespace
{
/// @brief Export only scalar and vector floats the portable draw packet can supply.
void collect_constants(ID3D12ShaderReflectionConstantBuffer& buffer, UINT variables,
                       std::vector<pixel_constant>& output)
{
    for (UINT index = 0; index < variables; ++index)
    {
        auto* variable = buffer.GetVariableByIndex(index);
        D3D12_SHADER_VARIABLE_DESC field{};
        D3D12_SHADER_TYPE_DESC type{};
        check(variable->GetDesc(&field), "describe pixel field");
        check(variable->GetType()->GetDesc(&type), "describe pixel field type");
        if (type.Type == D3D_SVT_FLOAT && type.Elements == 0 && type.Rows == 1 &&
            (type.Class == D3D_SVC_SCALAR || type.Class == D3D_SVC_VECTOR) && type.Columns >= 1 &&
            type.Columns <= 4 && field.StartOffset % 4 == 0 &&
            field.StartOffset + type.Columns * 4 <= 64)
        {
            output.push_back(
                {field.Name, field.StartOffset, type.Columns, type.Class == D3D_SVC_VECTOR});
        }
    }
}

/// @brief Reject resources outside the fixed b0 and opt-in pixel bindings.
void reflect(IDxcResult& result, const shader_input& shader, compiled_shader& output)
{
    com_ptr<IDxcBlob> metadata;
    check(result.GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&metadata), nullptr),
          "read shader reflection");
    com_ptr<IDxcUtils> utilities;
    check(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utilities)),
          "create reflection utilities");
    DxcBuffer input{metadata->GetBufferPointer(), metadata->GetBufferSize(), 0};
    com_ptr<ID3D12ShaderReflection> reflection;
    check(utilities->CreateReflection(&input, IID_PPV_ARGS(&reflection)), "reflect shader ABI");
    D3D12_SHADER_DESC description{};
    check(reflection->GetDesc(&description), "describe shader bindings");
    for (UINT index = 0; index < description.BoundResources; ++index)
    {
        D3D12_SHADER_INPUT_BIND_DESC binding{};
        check(reflection->GetResourceBindingDesc(index, &binding), "describe shader binding");
        bool allowed = false;
        if (binding.Space == 0 && binding.BindPoint == 0 && binding.BindCount == 1)
        {
            if (binding.Type == D3D_SIT_CBUFFER)
            {
                D3D12_SHADER_BUFFER_DESC buffer{};
                check(reflection->GetConstantBufferByName(binding.Name)->GetDesc(&buffer),
                      "describe draw constants");
                allowed = buffer.Size <= 80;
            }
            else if (shader.pixel && binding.Type == D3D_SIT_TEXTURE &&
                     binding.Dimension == D3D_SRV_DIMENSION_TEXTURE2D &&
                     binding.ReturnType == D3D_RETURN_TYPE_FLOAT)
            {
                allowed = true;
                output.textured = true;
            }
            else if (shader.pixel && binding.Type == D3D_SIT_SAMPLER &&
                     (binding.uFlags & D3D_SIF_COMPARISON_SAMPLER) == 0)
            {
                allowed = true;
            }
        }

        if (shader.pixel && shader.pixel_parameters && binding.Type == D3D_SIT_CBUFFER &&
            binding.Space == 0 && binding.BindPoint == 1 && binding.BindCount == 1)
        {
            D3D12_SHADER_BUFFER_DESC buffer{};
            auto* constants = reflection->GetConstantBufferByName(binding.Name);
            check(constants->GetDesc(&buffer), "describe pixel parameters");
            allowed = buffer.Size <= 64;
            output.pixel_parameter_bytes = buffer.Size;
            if (allowed && shader.collect_constants)
            {
                collect_constants(*constants, buffer.Variables, output.constants);
            }
        }

        if (!allowed)
        {
            throw std::invalid_argument("shader binding exceeds the declared graphics ABI");
        }
    }
}
} // namespace

/// @brief Compile trusted UTF-8 HLSL without a file include handler, then validate resource
/// bindings.
compiled_shader compile_pass_shader(shader_input shader)
{
    com_ptr<IDxcCompiler3> compiler;
    check(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)),
          "create pass shader compiler");
    const std::wstring wide_entry(shader.entry.begin(), shader.entry.end());
    const wchar_t* arguments[]{
        L"-E",  wide_entry.c_str(), L"-T", shader.pixel ? L"ps_6_0" : L"vs_6_0", L"-Ges", L"-WX",
        L"-Zpr"};
    DxcBuffer input{shader.source.data(), shader.source.size(), DXC_CP_UTF8};
    com_ptr<IDxcResult> result;
    check(compiler->Compile(&input, arguments, static_cast<UINT32>(std::size(arguments)), nullptr,
                            IID_PPV_ARGS(&result)),
          "compile pass shader");
    HRESULT status = E_FAIL;
    check(result->GetStatus(&status), "query pass shader status");
    if (FAILED(status))
    {
        com_ptr<IDxcBlobUtf8> errors;
        check(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr),
              "read pass shader errors");
        throw std::runtime_error(errors ? errors->GetStringPointer() : "shader compilation failed");
    }

    compiled_shader output;
    reflect(*result.Get(), shader, output);
    check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&output.code), nullptr),
          "read pass shader object");
    return output;
}

/// @brief Verify size and sampling requirements for a declared pixel family.
void validate_pixel_resources(const compiled_shader& shader, pixel_resource_policy policy)
{
    const bool sampled = policy == pixel_resource_policy::constants_and_texture;
    if (policy != pixel_resource_policy::infer &&
        (shader.pixel_parameter_bytes != (sampled ? 16U : 64U) || shader.textured != sampled))
    {
        throw std::invalid_argument("Pixel shader does not match the material bindings");
    }
}
} // namespace atlas::renderer::detail

namespace atlas::renderer
{
/// @brief Compile the pixel entry and export its portable float metadata.
std::vector<pixel_constant> reflect_pixel_constants(const pipeline_description& description)
{
    description.validate();
    if (description.program != shader_program::custom || !description.pixel_parameters)
    {
        throw std::invalid_argument("Pixel constant reflection requires a custom shader with b1");
    }

    auto shader = detail::compile_pass_shader(
        {description.source, description.pixel_entry, true, true, true});
    detail::validate_pixel_resources(shader, description.pixel_resources);
    return std::move(shader.constants);
}
} // namespace atlas::renderer
