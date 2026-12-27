/** @file @brief In-memory DXC compilation and fixed resource-binding ABI validation. */
#include "native_passes.hpp"
#include <d3d12shader.h>

namespace atlas::renderer::detail
{
namespace
{
/// @brief Export only scalar and vector floats the portable draw packet can supply.
bool collect_constants(ID3D12ShaderReflectionConstantBuffer& buffer, UINT variables,
                       std::vector<pixel_constant>& output)
{
    for (UINT index = 0; index < variables; ++index)
    {
        auto* variable = buffer.GetVariableByIndex(index);
        D3D12_SHADER_VARIABLE_DESC field{};
        D3D12_SHADER_TYPE_DESC type{};
        if (FAILED(variable->GetDesc(&field)))
        {
            return false;
        }

        if (FAILED(variable->GetType()->GetDesc(&type)))
        {
            return false;
        }

        if (type.Type == D3D_SVT_FLOAT && type.Elements == 0 && type.Rows == 1 &&
            (type.Class == D3D_SVC_SCALAR || type.Class == D3D_SVC_VECTOR) && type.Columns >= 1 &&
            type.Columns <= 4 && field.StartOffset % 4 == 0 &&
            field.StartOffset + type.Columns * 4 <= 64)
        {
            output.push_back(
                {field.Name, field.StartOffset, type.Columns, type.Class == D3D_SVC_VECTOR});
        }
    }

    return true;
}

/// @brief Reject resources outside the fixed b0 and opt-in pixel bindings.
resource_result<void> reflect(IDxcResult& result, const shader_input& shader,
                              compiled_shader& output)
{
    com_ptr<IDxcBlob> metadata;
    if (FAILED(result.GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&metadata), nullptr)))
    {
        return resource_result<void>::failure(resource_errc::backend_failed);
    }

    com_ptr<IDxcUtils> utilities;
    if (FAILED(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utilities))))
    {
        return resource_result<void>::failure(resource_errc::backend_failed);
    }

    DxcBuffer input{metadata->GetBufferPointer(), metadata->GetBufferSize(), 0};
    com_ptr<ID3D12ShaderReflection> reflection;
    if (FAILED(utilities->CreateReflection(&input, IID_PPV_ARGS(&reflection))))
    {
        return resource_result<void>::failure(resource_errc::backend_failed);
    }

    D3D12_SHADER_DESC description{};
    if (FAILED(reflection->GetDesc(&description)))
    {
        return resource_result<void>::failure(resource_errc::backend_failed);
    }

    for (UINT index = 0; index < description.BoundResources; ++index)
    {
        D3D12_SHADER_INPUT_BIND_DESC binding{};
        if (FAILED(reflection->GetResourceBindingDesc(index, &binding)))
        {
            return resource_result<void>::failure(resource_errc::backend_failed);
        }

        bool allowed = false;
        if (binding.Space == 0 && binding.BindPoint == 0 && binding.BindCount == 1)
        {
            if (binding.Type == D3D_SIT_CBUFFER)
            {
                D3D12_SHADER_BUFFER_DESC buffer{};
                if (FAILED(reflection->GetConstantBufferByName(binding.Name)->GetDesc(&buffer)))
                {
                    return resource_result<void>::failure(resource_errc::backend_failed);
                }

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
            if (FAILED(constants->GetDesc(&buffer)))
            {
                return resource_result<void>::failure(resource_errc::backend_failed);
            }

            allowed = buffer.Size <= 64;
            output.pixel_parameter_bytes = buffer.Size;
            if (allowed && shader.collect_constants)
            {
                if (!collect_constants(*constants, buffer.Variables, output.constants))
                {
                    return resource_result<void>::failure(resource_errc::backend_failed);
                }
            }
        }

        if (!allowed)
        {
            return resource_result<void>::failure(resource_errc::invalid_shader_interface);
        }
    }

    return resource_result<void>::success();
}
} // namespace

/// @brief Compile trusted UTF-8 HLSL without a file include handler, then validate resource
/// bindings.
resource_result<compiled_shader> compile_pass_shader(shader_input shader)
{
    using compilation = resource_result<compiled_shader>; ///< Validated object code and metadata.
    com_ptr<IDxcCompiler3> compiler;
    if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))))
    {
        return compilation::failure(resource_errc::backend_failed);
    }

    const std::wstring wide_entry(shader.entry.begin(), shader.entry.end());
    const wchar_t* arguments[]{
        L"-E",  wide_entry.c_str(), L"-T", shader.pixel ? L"ps_6_0" : L"vs_6_0", L"-Ges", L"-WX",
        L"-Zpr"};
    DxcBuffer input{shader.source.data(), shader.source.size(), DXC_CP_UTF8};
    com_ptr<IDxcResult> result;
    if (FAILED(compiler->Compile(&input, arguments, static_cast<UINT32>(std::size(arguments)),
                                 nullptr, IID_PPV_ARGS(&result))))
    {
        return compilation::failure(resource_errc::backend_failed);
    }

    HRESULT status = E_FAIL;
    if (FAILED(result->GetStatus(&status)))
    {
        return compilation::failure(resource_errc::backend_failed);
    }

    if (FAILED(status))
    {
        return compilation::failure(resource_errc::shader_compilation);
    }

    compiled_shader output;
    const auto reflected = reflect(*result.Get(), shader, output);
    if (const auto* error = reflected.error_if())
    {
        return compilation::failure(*error);
    }

    if (FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&output.code), nullptr)))
    {
        return compilation::failure(resource_errc::backend_failed);
    }

    return compilation::success(std::move(output));
}

/// @brief Verify size and sampling requirements for a declared pixel family.
bool valid_pixel_resources(const compiled_shader& shader, pixel_resource_policy policy)
{
    const bool sampled = policy == pixel_resource_policy::constants_and_texture;
    return policy == pixel_resource_policy::infer ||
           (shader.pixel_parameter_bytes == (sampled ? 16U : 64U) && shader.textured == sampled);
}

/// @brief Compile the pixel entry and export its portable float metadata.
resource_result<std::vector<pixel_constant>>
reflect_pixel_constants(const pipeline_description& description)
{
    using reflected = resource_result<std::vector<pixel_constant>>; ///< Checked pixel ABI.
    auto shader =
        compile_pass_shader({description.source, description.pixel_entry, true, true, true});
    if (const auto* error = shader.error_if())
    {
        return reflected::failure(*error);
    }

    if (!valid_pixel_resources(*shader.value_if(), description.pixel_resources))
    {
        return reflected::failure(resource_errc::invalid_shader_interface);
    }

    return reflected::success(std::move(shader.value_if()->constants));
}
} // namespace atlas::renderer::detail
