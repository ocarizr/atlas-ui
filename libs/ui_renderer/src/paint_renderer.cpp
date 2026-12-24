/** @file @brief Coordinator-only upload and order-preserving adjacent draw batching. */
#include "material_shader.hpp"
#include "paint_draws.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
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
renderer::pipeline_description material_pipeline(material_shader source)
{
    if (!source.key || source.kind > ui::material_kind::shape || source.hlsl.empty() ||
        source.hlsl.size() > std::size_t{1024} * 1024 - detail::authored_pixel_entry.size() ||
        source.hlsl.find('\0') != std::string_view::npos)
    {
        throw std::invalid_argument("Invalid UI material shader registration");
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
std::vector<material_parameter> reflect_material_parameters(material_shader source)
{
    const auto fields = renderer::reflect_pixel_constants(material_pipeline(source));
    const auto channels = detail::material_channels(source.kind);
    std::vector<material_parameter> result;
    for (const auto& field : fields)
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

    return result;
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

    void check() const
    {
        if (owner != std::this_thread::get_id() || busy)
        {
            throw std::logic_error("UI renderer requires its non-reentrant GPU coordinator");
        }
    } ///< Check before touching borrowed graphics services.

    /// @brief Retire detached stream revisions and compile only newly visible shaders.
    void prepare_authored_materials(paint_list list)
    {
        if (list.quads.size() > 65536)
        {
            throw std::invalid_argument("UI shader collection exceeds its quad budget");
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
                passes.release(it->second.pipeline);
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

            try
            {
                auto description =
                    material_pipeline({key, material->kind, *material->shader_source});
                description.color_format = color_format;
                entry->second.pipeline = passes.create_pipeline(description);
            }
            catch (const std::exception& error)
            {
                diagnostics::write(destinations, diagnostics::log_level::warning, "ui.material",
                                   error.what());
            }
        }
    }

    /// @brief Compile material pipelines on first use and retain them until graphics teardown.
    void prepare_materials(paint_list list)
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
                pipeline = passes.create_pipeline(description);
            }
        }
    }

    renderer::resource_store& resources;               ///< Outlives this adapter.
    renderer::pass_renderer& passes;                   ///< Outlives this adapter.
    std::shared_ptr<std::pmr::memory_resource> memory; ///< CPU upload preparation allocation.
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
    bool busy = false;                          ///< Reject diagnostic callback reentry.
}; ///< No GPU resources cross into immutable UI packets.

/// @brief Roll back the first pipeline if the second pipeline cannot be created.
paint_renderer::paint_renderer(renderer::resource_store& resources, renderer::pass_renderer& passes,
                               std::shared_ptr<std::pmr::memory_resource> memory,
                               diagnostics::services destinations,
                               renderer::texture_format color_format)
{
    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    impl_ = std::make_unique<impl>(resources, passes, std::move(memory), std::move(destinations),
                                   color_format);
    impl_->busy = true;
    renderer::pipeline_description description;
    description.blend = renderer::blend_mode::straight_alpha;
    description.color_format = color_format;
    impl_->solid = passes.create_pipeline(description);
    try
    {
        description.program = renderer::shader_program::textured;
        impl_->textured = passes.create_pipeline(description);
    }
    catch (...)
    {
        passes.release(impl_->solid);
        throw;
    }

    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.renderer",
                       "UI pipelines initialized");
    impl_->busy = false;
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
            impl_->passes.release(binding.second.pipeline);
        }
    }

    if (impl_->shape_material.owner != 0)
    {
        impl_->passes.release(impl_->shape_material);
    }

    if (impl_->texture_material.owner != 0)
    {
        impl_->passes.release(impl_->texture_material);
    }

    impl_->passes.release(impl_->textured);
    impl_->passes.release(impl_->solid);
}

/// @brief Failed compile, reflection or capacity validation leaves the key unpublished.
void paint_renderer::register_shader(material_shader source)
{
    impl_->check();
    impl_->busy = true;
    const reset_busy guard{impl_->busy};
    const diagnostics::operation_scope scope{impl_->destinations,
                                             {"ui.renderer.register_shader", "ui.cpu"}};
    auto description = material_pipeline(source);
    description.color_format = impl_->color_format;
    const auto [entry, inserted] =
        impl_->custom.try_emplace(source.key, detail::custom_pipeline{source.kind, {}});
    if (!inserted)
    {
        throw std::invalid_argument("Duplicate UI material shader key");
    }

    try
    {
        entry->second.pipeline = impl_->passes.create_pipeline(description);
    }
    catch (...)
    {
        impl_->custom.erase(entry);
        throw;
    }
}

/// @brief Stale packets fail immediately while submitted GPU work retains its native PSO.
void paint_renderer::release_shader(std::uint64_t key)
{
    impl_->check();
    const auto found = impl_->custom.find(key);
    if (found == impl_->custom.end())
    {
        throw std::invalid_argument("Unknown UI material shader key");
    }

    if (found->second.pipeline.owner)
    {
        impl_->passes.release(found->second.pipeline);
    }

    impl_->custom.erase(found);
}

/// @brief Upload one contiguous vertex buffer and release its handle after fenced submission.
renderer::completion_token paint_renderer::submit(const ui::paint_snapshot& snapshot,
                                                  renderer::texture_handle target,
                                                  renderer::surface_extent extent,
                                                  std::span<const texture_binding> textures,
                                                  renderer::recording_executor* recorder)
{
    return submit_quads({snapshot.viewport(), snapshot.quads()}, target, extent, textures,
                        recorder);
}

/// @brief Submit caller-ordered quads without borrowing a mutable UI tree.
renderer::completion_token paint_renderer::submit_quads(paint_list list,
                                                        renderer::texture_handle target,
                                                        renderer::surface_extent extent,
                                                        std::span<const texture_binding> textures,
                                                        renderer::recording_executor* recorder)
{
    impl_->check();
    impl_->busy = true;

    const reset_busy guard{impl_->busy};

    const diagnostics::operation_scope scope{impl_->destinations, {"ui.renderer.submit", "ui.cpu"}};
    detail::draw_preparation prepared{impl_->memory.get()};
    impl_->prepare_authored_materials(list);
    impl_->prepare_materials(list);
    const detail::paint_pipelines pipelines{impl_->solid, impl_->textured, impl_->texture_material,
                                            impl_->shape_material, impl_->custom};
    detail::prepare_draws(list, target, extent, textures, pipelines, impl_->memory.get(), prepared);
    auto& vertices = prepared.vertices;
    auto& pass = prepared.pass;
    renderer::buffer_handle buffer;
    try
    {
        if (!vertices.empty())
        {
            const diagnostics::operation_scope upload{impl_->destinations,
                                                      {"ui.renderer.upload", "ui.cpu"}};
            buffer = impl_->resources.create_buffer({vertices.size() * sizeof(renderer::vertex)});
            impl_->resources.upload(buffer, std::as_bytes(std::span{vertices}));
            for (auto& draw : pass.draws)
            {
                draw.vertices = buffer;
            }
        }

        const auto count = pass.draws.size();
        const std::array descriptions{std::move(pass)};
        const renderer::frame_plan plan{descriptions};
        const auto completion =
            recorder ? impl_->passes.submit(plan, *recorder) : impl_->passes.submit(plan);
        if (buffer.owner != 0)
        {
            impl_->resources.release(buffer);
        }

        impl_->draws = count;
        impl_->vertex_bytes = vertices.size() * sizeof(renderer::vertex);
        return completion;
    }
    catch (...)
    {
        if (buffer.owner != 0)
        {
            impl_->resources.release(buffer);
        }

        diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "ui.renderer",
                           "UI submission failed");
        throw;
    }
}

/// @brief Statistics follow the same coordinator/reentrancy rule as submission.
std::size_t paint_renderer::last_draws() const
{
    impl_->check();
    return impl_->draws;
}

/// @brief Report uploaded geometry independently of root constants.
std::size_t paint_renderer::last_vertex_bytes() const
{
    impl_->check();
    return impl_->vertex_bytes;
}
} // namespace atlas::ui_renderer
