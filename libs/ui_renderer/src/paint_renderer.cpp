/** @file @brief Coordinator-only upload and order-preserving adjacent draw batching. */
#include "material_shader.hpp"
#include "paint_draws.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>
#include <thread>
#include <vector>

namespace atlas::ui_renderer
{
namespace
{
/// @brief Restore the coordinator's non-reentrant scope on every exit.
struct reset_busy
{
    bool& busy; ///< Borrowed coordinator flag.

    ~reset_busy()
    {
        busy = false;
    } ///< Restore after native operations and diagnostic callbacks unwind.
};

/// @brief Apply the same pixel source wrapper during admission and reflection.
std::optional<renderer::pipeline_description> material_pipeline(material_shader source)
{
    if (!source.key || source.kind > ui::material_kind::shape || source.hlsl.empty() ||
        source.hlsl.size() > std::size_t{1024} * 1024 - detail::authored_pixel_entry.size() ||
        source.hlsl.find('\0') != std::string_view::npos)
    {
        return std::nullopt;
    }

    renderer::pipeline_description description;
    description.program = renderer::shader_program::custom;
    description.blend = renderer::blend_mode::straight_alpha;
    description.source = source.hlsl;
    description.source.append(detail::authored_pixel_entry);
    description.pixel_parameters = true;
    description.builtin_vertex = true;
    description.pixel_resources = source.kind == ui::material_kind::shape
                                      ? renderer::pixel_resource_policy::constants_only
                                      : renderer::pixel_resource_policy::constants_and_texture;
    return description;
}
} // namespace

/// @brief Map each compatible reflected lane back to its portable command.
paint_result<std::vector<material_parameter>> reflect_material_parameters(material_shader source)
{
    /// @brief All reflected fields or an invalid material description.
    using reflected = paint_result<std::vector<material_parameter>>;
    auto description = material_pipeline(source);
    if (!description)
    {
        return reflected::failure(paint_errc::shader);
    }

    const auto fields = renderer::try_reflect_pixel_constants(*description);
    if (!fields.has_value())
    {
        return reflected::failure(paint_errc::pipeline);
    }

    const auto channels = detail::material_channels(source.kind);
    std::vector<material_parameter> result;
    for (const auto& field : *fields.value_if())
    {
        const auto first = field.byte_offset / sizeof(float);
        for (std::size_t component = 0;
             component < field.components && first + component < channels.size(); ++component)
        {
            auto name = field.name;
            if (field.vector)
            {
                name += '.';
                name += std::string_view{"xyzw"}[component];
            }

            result.push_back({channels[first + component], std::move(name)});
        }
    }

    return reflected::success(std::move(result));
}

class paint_renderer::impl
{
  public:
    impl(renderer::resource_store& store, renderer::pass_renderer& renderer,
         std::shared_ptr<std::pmr::memory_resource> resource, diagnostics::services services,
         renderer::texture_format format)
        : resources(store), passes(renderer), memory(std::move(resource)),
          destinations(std::move(services)), custom(memory.get()), color_format(format)
    {
    } ///< Service lifetime is supplied by the composition root.

    bool available() const noexcept
    {
        return owner == std::this_thread::get_id() && !busy;
    } ///< Check before touching borrowed graphics services.

    /// @brief Retire detached stream revisions and compile only newly visible shaders.
    bool prepare_authored_materials(paint_list list)
    {
        if (list.quads.size() > 65536)
        {
            return false;
        }

        std::map<std::uint64_t, const ui::material_style*> wanted;
        for (const auto& quad : list.quads)
        {
            if (quad.material && quad.material->shader_source)
            {
                wanted.try_emplace(quad.material->shader, &*quad.material);
            }
        }

        for (auto it = custom.begin(); it != custom.end();)
        {
            if (!it->second.managed || wanted.contains(it->first))
            {
                ++it;
                continue;
            }

            if (it->second.pipeline.owner)
            {
                if (!passes.try_release(it->second.pipeline).has_value())
                {
                    return false;
                }
            }

            it = custom.erase(it);
        }

        for (const auto& [key, material] : wanted)
        {
            const auto [entry, inserted] =
                custom.try_emplace(key, detail::custom_pipeline{material->kind, {}, true});
            if (!inserted)
            {
                continue;
            }

            auto description = material_pipeline({key, material->kind, *material->shader_source});
            if (description)
            {
                description->color_format = color_format;
                const auto created = passes.try_create_pipeline(*description);
                if (const auto* handle = created.value_if())
                {
                    entry->second.pipeline = *handle;
                    continue;
                }
            }

            diagnostics::write(destinations, diagnostics::log_level::warning, "ui.material",
                               "Authored shader rejected, using the built-in material");
        }

        return true;
    }

    /// @brief Compile material pipelines on first use and retain them until graphics teardown.
    bool prepare_materials(paint_list list)
    {
        for (const auto& quad : list.quads)
        {
            if (!quad.material)
            {
                continue;
            }

            const auto custom_shader = custom.find(quad.material->shader);
            if (quad.material->shader != 0 &&
                (custom_shader == custom.end() || custom_shader->second.pipeline.owner != 0))
            {
                continue;
            }

            const auto kind = quad.material->kind;
            auto& pipeline = kind == ui::material_kind::shape ? shape_material : texture_material;
            if (pipeline.owner == 0)
            {
                renderer::pipeline_description description;
                description.program = renderer::shader_program::custom;
                description.source = detail::material_shader;
                description.blend = renderer::blend_mode::straight_alpha;
                description.pixel_parameters = true;
                description.color_format = color_format;
                description.pixel_entry =
                    kind == ui::material_kind::shape ? "shape_main" : "texture_main";
                const auto created = passes.try_create_pipeline(description);
                if (!created.has_value())
                {
                    return false;
                }

                pipeline = *created.value_if();
            }
        }

        return true;
    }

    renderer::resource_store& resources;               ///< Outlives this adapter.
    renderer::pass_renderer& passes;                   ///< Outlives this adapter.
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Persistent shader registry storage.
    diagnostics::services destinations;                ///< Optional logging/profiling endpoints.
    detail::custom_pipelines custom;       ///< Registered keys with owner-local pipeline handles.
    renderer::texture_format color_format; ///< Attachment format shared by all UI pipelines.
    const std::thread::id owner = std::this_thread::get_id(); ///< Native graphics owner.
    renderer::pipeline_handle solid;            ///< Reused straight-alpha solid pipeline.
    renderer::pipeline_handle textured;         ///< Reused straight-alpha sampled pipeline.
    renderer::pipeline_handle texture_material; ///< Optional texture parameter shader.
    renderer::pipeline_handle shape_material;   ///< Optional signed-distance shader.
    std::size_t vertex_bytes = 0;               ///< Last successful vertex upload size.
    std::size_t draws = 0;                      ///< Last successful submitted batch count.
    std::shared_ptr<paint_scratch> scratch;     ///< Optional temporary upload arena.
    bool busy = false;                          ///< Reject diagnostic callback reentry.
}; ///< No GPU resources cross into immutable UI packets.

/// @brief Roll back the first pipeline if the second pipeline cannot be created.
paint_result<std::unique_ptr<paint_renderer>>
paint_renderer::create(renderer::resource_store& resources, renderer::pass_renderer& passes,
                       std::shared_ptr<std::pmr::memory_resource> memory,
                       diagnostics::services destinations, renderer::texture_format color_format,
                       std::shared_ptr<paint_scratch> scratch)
{
    /// @brief Only an adapter with both pipelines is published.
    using initialized = paint_result<std::unique_ptr<paint_renderer>>;
    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    auto state = std::make_unique<impl>(resources, passes, std::move(memory),
                                        std::move(destinations), color_format);
    state->scratch = std::move(scratch);
    std::unique_ptr<paint_renderer> adapter{new (std::nothrow) paint_renderer};
    if (!adapter)
    {
        return initialized::failure(paint_errc::scratch);
    }

    adapter->impl_ = std::move(state);
    auto& pending = *adapter->impl_;
    renderer::pipeline_description description;
    description.blend = renderer::blend_mode::straight_alpha;
    description.color_format = color_format;
    const auto solid = passes.try_create_pipeline(description);
    if (!solid.has_value())
    {
        return initialized::failure(paint_errc::pipeline);
    }

    pending.solid = *solid.value_if();
    description.program = renderer::shader_program::textured;
    const auto textured = passes.try_create_pipeline(description);
    if (!textured.has_value())
    {
        return initialized::failure(paint_errc::pipeline);
    }

    pending.textured = *textured.value_if();

    diagnostics::write(pending.destinations, diagnostics::log_level::debug, "ui.renderer",
                       "UI pipelines initialized");
    return initialized::success(std::move(adapter));
}

/// @brief Renderer fences retain native pipeline objects after their public handles are released.
paint_renderer::~paint_renderer()
{
    if (impl_->owner != std::this_thread::get_id() || impl_->busy)
    {
        std::terminate();
    }

    impl_->busy = true;
    for (const auto& binding : impl_->custom)
    {
        if (binding.second.pipeline.owner)
        {
            (void)impl_->passes.try_release(binding.second.pipeline);
        }
    }

    if (impl_->shape_material.owner != 0)
    {
        (void)impl_->passes.try_release(impl_->shape_material);
    }

    if (impl_->texture_material.owner != 0)
    {
        (void)impl_->passes.try_release(impl_->texture_material);
    }

    if (impl_->textured.owner)
    {
        (void)impl_->passes.try_release(impl_->textured);
    }

    if (impl_->solid.owner)
    {
        (void)impl_->passes.try_release(impl_->solid);
    }
}

/// @brief Failed compile, reflection or capacity validation leaves the key unpublished.
paint_result<void> paint_renderer::register_shader(material_shader source)
{
    if (!impl_->available())
    {
        return paint_result<void>::failure(paint_errc::owner);
    }

    impl_->busy = true;
    const reset_busy guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.renderer.register_shader", "ui.cpu"}};
    auto description = material_pipeline(source);
    if (!description)
    {
        scope.fail();
        return paint_result<void>::failure(paint_errc::shader);
    }

    description->color_format = impl_->color_format;
    const auto [entry, inserted] =
        impl_->custom.try_emplace(source.key, detail::custom_pipeline{source.kind, {}});
    if (!inserted)
    {
        scope.fail();
        return paint_result<void>::failure(paint_errc::duplicate_key);
    }

    const auto created = impl_->passes.try_create_pipeline(*description);
    if (!created.has_value())
    {
        impl_->custom.erase(entry);
        scope.fail();
        return paint_result<void>::failure(paint_errc::pipeline);
    }

    entry->second.pipeline = *created.value_if();
    return paint_result<void>::success();
}

/// @brief Stale packets fail immediately while submitted GPU work retains its native PSO.
paint_result<void> paint_renderer::release_shader(std::uint64_t key)
{
    if (!impl_->available())
    {
        return paint_result<void>::failure(paint_errc::owner);
    }

    impl_->busy = true;
    const reset_busy guard{impl_->busy};
    const auto found = impl_->custom.find(key);
    if (found == impl_->custom.end())
    {
        return paint_result<void>::failure(paint_errc::shader);
    }

    if (found->second.pipeline.owner &&
        !impl_->passes.try_release(found->second.pipeline).has_value())
    {
        return paint_result<void>::failure(paint_errc::pipeline);
    }

    impl_->custom.erase(found);
    return paint_result<void>::success();
}

/// @brief Upload one contiguous vertex buffer and release its handle after fenced submission.
paint_result<renderer::completion_token>
paint_renderer::submit(const ui::paint_snapshot& snapshot, renderer::texture_handle target,
                       renderer::surface_extent extent, std::span<const texture_binding> textures,
                       renderer::recording_executor* recorder)
{
    return submit_quads({snapshot.viewport(), snapshot.quads()}, target, extent, textures,
                        recorder);
}

/// @brief Submit caller-ordered quads without borrowing a mutable UI tree.
paint_result<renderer::completion_token> paint_renderer::submit_quads(
    paint_list list, renderer::texture_handle target, renderer::surface_extent extent,
    std::span<const texture_binding> textures, renderer::recording_executor* recorder)
{
    /// @brief A fence is published only after the entire ordered pass is admitted.
    using submission = paint_result<renderer::completion_token>;
    if (!impl_->available())
    {
        return submission::failure(paint_errc::owner);
    }

    impl_->busy = true;
    const reset_busy guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.renderer.submit", "ui.cpu"}};
    detail::draw_preparation prepared{impl_->scratch.get()};
    if (list.quads.size() > 65536)
    {
        scope.fail();
        return submission::failure(paint_errc::request);
    }

    if (!impl_->prepare_authored_materials(list) || !impl_->prepare_materials(list))
    {
        scope.fail();
        return submission::failure(paint_errc::pipeline);
    }

    const detail::paint_pipelines pipelines{impl_->solid, impl_->textured, impl_->texture_material,
                                            impl_->shape_material, impl_->custom};
    const auto draws = detail::prepare_draws(list, target, extent, textures, pipelines,
                                             impl_->scratch.get(), prepared);
    if (const auto* error = draws.error_if())
    {
        scope.fail();
        return submission::failure(*error);
    }

    const auto vertices = std::span{prepared.vertices.data(), prepared.count};
    auto& pass = prepared.pass;
    renderer::buffer_handle buffer;
    if (!vertices.empty())
    {
        diagnostics::operation_measurement upload{impl_->destinations,
                                                  {"ui.renderer.upload", "ui.cpu"}};
        const auto allocated = impl_->resources.try_create_buffer({vertices.size_bytes()});
        if (!allocated.has_value())
        {
            upload.fail();
            scope.fail();
            return submission::failure(paint_errc::upload);
        }

        buffer = *allocated.value_if();
        if (!impl_->resources.try_upload(buffer, std::as_bytes(vertices)).has_value())
        {
            (void)impl_->resources.try_release(buffer);
            upload.fail();
            scope.fail();
            return submission::failure(paint_errc::upload);
        }

        for (auto& draw : pass.draws)
        {
            draw.vertices = buffer;
        }
    }

    const auto count = pass.draws.size();
    const std::array descriptions{std::move(pass)};
    const renderer::frame_plan plan{descriptions};
    const auto completion =
        recorder ? impl_->passes.try_submit(plan, *recorder) : impl_->passes.try_submit(plan);
    if (buffer.owner != 0)
    {
        (void)impl_->resources.try_release(buffer);
    }

    if (!completion.has_value())
    {
        diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "ui.renderer",
                           "UI submission failed");
        scope.fail();
        return submission::failure(paint_errc::submission);
    }

    impl_->draws = count;
    impl_->vertex_bytes = vertices.size_bytes();
    return submission::success(*completion.value_if());
}

/// @brief Statistics follow the same coordinator/reentrancy rule as submission.
paint_result<std::size_t> paint_renderer::last_draws() const
{
    return impl_->available() ? paint_result<std::size_t>::success(impl_->draws)
                              : paint_result<std::size_t>::failure(paint_errc::owner);
}

/// @brief Report uploaded geometry independently of root constants.
paint_result<std::size_t> paint_renderer::last_vertex_bytes() const
{
    return impl_->available() ? paint_result<std::size_t>::success(impl_->vertex_bytes)
                              : paint_result<std::size_t>::failure(paint_errc::owner);
}
} // namespace atlas::ui_renderer
