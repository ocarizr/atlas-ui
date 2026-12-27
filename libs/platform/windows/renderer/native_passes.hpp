/** @file @brief D3D12 pipeline and bounded pass-recording implementation. */
#pragma once
#include "gpu_timing.hpp"
#include "graphics_state_cache.hpp"
#include "native_resources.hpp"
#include "pass_backend.hpp"
#include "recording_plan.hpp"
#include <dxcapi.h>

namespace atlas::renderer::detail
{
/// @brief Compiled native pipeline and its fixed root ABI.
struct native_pipeline final : gpu_pipeline
{
    com_ptr<ID3D12RootSignature> root;  ///< b0 constants, pixel t0/static s0, optional pixel b1.
    com_ptr<ID3D12PipelineState> state; ///< Immutable graphics state.
    bool pixel_parameters = false;      ///< Additional pixel constants in this root signature.
};

/// @brief Compiler output includes reflection-derived texture requirements.
struct compiled_shader
{
    com_ptr<IDxcBlob> code;                  ///< DXIL executable bytes.
    bool textured = false;                   ///< Pixel shader reads the validated t0 binding.
    std::uint32_t pixel_parameter_bytes = 0; ///< Reflected size of the optional pixel b1 binding.
    std::vector<pixel_constant> constants;   ///< Present on an explicit reflection request.
};

/// @brief Named compiler inputs avoid interchangeable source/entry arguments.
struct shader_input
{
    std::string_view source;        ///< Borrowed HLSL source.
    std::string_view entry;         ///< Validated entry identifier.
    bool pixel = false;             ///< Pixel or vertex stage.
    bool pixel_parameters = false;  ///< Pixel b1 opt-in.
    bool collect_constants = false; ///< Reflect scalar and vector declarations on request.
};

resource_result<compiled_shader>
compile_pass_shader(shader_input input); ///< Compile memory only and validate resource ABI.
/// @brief Apply the same family contract to reflection and pipeline creation.
bool valid_pixel_resources(const compiled_shader& shader, pixel_resource_policy policy);
pipeline_result create_pass_pipeline(
    native_device& context,
    const pipeline_description& description); ///< Build native state before publishing identity.

/// @brief Exclusive recording state retained until its queue fence completes.
struct pass_batch
{
    graphics_state_cache bindings;             ///< Exclusive to this list and invalidated on reset.
    com_ptr<ID3D12CommandAllocator> allocator; ///< Never reset before completion.
    com_ptr<ID3D12GraphicsCommandList> commands; ///< Exclusive command list.
    com_ptr<ID3D12DescriptorHeap> colors;        ///< CPU RTV slots for this batch.
    com_ptr<ID3D12DescriptorHeap> depths;        ///< CPU DSV slots for this batch.
};

/// @brief All lists belonging to one transaction share a protecting queue value.
struct pass_frame
{
    explicit pass_frame(std::pmr::memory_resource* memory) : batches(memory)
    {
    } ///< Retain selected metadata allocator.

    std::pmr::vector<pass_batch> batches; ///< Exclusive contexts, grown only before execution.
    std::uint64_t fence = 0;              ///< Protects every context in this frame.
    gpu_frame_timer timer;                ///< Queries/readback share the protecting frame fence.
};

/// @brief Ordered direct-queue pass execution sharing the resource store's device and SRV heap.
class native_passes final : public pass_backend
{
  public:
    native_passes(std::shared_ptr<native_resources> resources,
                  pass_limits limits); ///< Reserve bounded batch metadata.

    ~native_passes() override
    {
        resources->drain();
    } ///< Complete before command storage release.

    pipeline_result create(const pipeline_description& description) override
    {
        if (resources->context->health().lost())
        {
            return pipeline_result::failure(resource_errc::device_lost);
        }

        return create_pass_pipeline(*resources->context, description);
    } ///< Compile on the coordinator.

    result<std::uint64_t, recording_errc>
    submit(std::span<const resolved_pass> passes, recording_executor* executor,
           recording_options options,
           const diagnostics::services& destinations) override; ///< Join before ordered execution.

    bool frame_available() override
    {
        return pending.size() < limits.max_frames;
    } ///< Never wait for the GPU just to admit another submission.

    recording_statistics last_recording() const override
    {
        return statistics;
    } ///< Borrow last accepted counts.

    gpu_timing_statistics gpu_timing() const override
    {
        return timings;
    } ///< Last completed measurements.

    void collect(std::uint64_t completed) override; ///< Reclaim only completed batches.
    recording_result
    begin(pass_frame& frame,
          std::size_t count); ///< Reuse completed storage or admit exclusive contexts.
    bool record(pass_batch& batch, const resolved_pass& pass,
                const recording_section& section); ///< Record one contiguous pass section.
    std::shared_ptr<native_resources> resources;   ///< Pins queue, PMR and SRV heap.
    pass_limits limits;                            ///< Fixed recording capacities.
    std::pmr::vector<pass_frame> pending;          ///< Pre-reserved in-flight frames.
    std::pmr::vector<pass_frame> reusable;         ///< Fence-completed reusable frames.
    recording_statistics statistics; ///< Published only after successful queue submission.
    gpu_timing_statistics timings;   ///< Harvested before query/context reuse.
};
} // namespace atlas::renderer::detail
