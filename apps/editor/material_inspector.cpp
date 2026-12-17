/** @file @brief Material asset history, typed edits and admitted shader revisions. */
#include "material_inspector.hpp"
#include "content_query.hpp"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <limits>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Preview shaders share a painter with document shaders, whose keys grow from one.
std::atomic<std::uint64_t> preview_shader_key{std::numeric_limits<std::uint64_t>::max()};

} // namespace

/// @brief Borrow the durable asset owner for this Inspector.
material_inspector::material_inspector(asset_repository& repository) : repository_{repository}
{
}

/// @brief Persist the shared template or only the local override slots.
std::string material_inspector::edit_state::xml() const
{
    return parent ? ui_content::write_material_xml(
                        ui_content::material_instance{*parent, value.parameters, value.texture})
                  : ui_content::write_material_edit_xml(value);
}

/// @brief Inherit the template texture when this asset has no assignment.
std::optional<assets::asset_ref> material_inspector::edit_state::texture() const
{
    return value.texture ? value.texture : inherited_texture;
}

/// @brief Resolve the current effective values through the shared material validator.
ui::material_style material_inspector::edit_state::resolved() const
{
    return ui::resolve_material(parent ? inherited : ui::material_style{.kind = value.kind},
                                value.parameters);
}

/// @brief Find the live typed record without borrowing a stale path.
const assets::asset_record& material_inspector::record(assets::asset_ref asset) const
{
    const auto& records = repository_.snapshot().document().records;
    const auto found = std::ranges::find(records, asset, &assets::asset_record::reference);
    if (found == records.end())
    {
        throw std::invalid_argument("The material input is no longer registered");
    }

    return *found;
}

/// @brief Compile accepted HLSL and describe its supported fixed binding family.
material_inspector::shader_state
material_inspector::compile(assets::asset_ref shader, jobs::job_system& jobs,
                            const diagnostics::services& sinks) const
{
    auto source = read_registered_source(repository_, record(shader), jobs, sinks);
    if (source.starts_with("\xef\xbb\xbf"))
    {
        source.erase(0, 3);
    }

    shader_state result;
    result.key = preview_shader_key.fetch_sub(1, std::memory_order_relaxed);
    result.source = std::make_shared<const std::string>(std::move(source));
    try
    {
        result.fields =
            ui_renderer::reflect_material_parameters({result.key, result.kind, *result.source});
    }
    catch (const std::invalid_argument&)
    {
        result.kind = ui::material_kind::texture;
        result.fields =
            ui_renderer::reflect_material_parameters({result.key, result.kind, *result.source});
    }

    return result;
}

/// @brief Resolve an editable asset and any inherited template without flattening assignments.
material_inspector::edit_state material_inspector::read(const assets::asset_record& asset,
                                                        jobs::job_system& jobs,
                                                        const diagnostics::services& sinks) const
{
    edit_state state;
    const auto bytes = read_registered_source(repository_, asset, jobs, sinks);
    try
    {
        state.value = ui_content::parse_material_edit_xml({bytes, asset.source.path});
    }
    catch (const std::invalid_argument&)
    {
        const auto runtime = ui_content::parse_material_xml({bytes, asset.source.path});
        const auto* instance = std::get_if<ui_content::material_instance>(&runtime);
        if (!instance)
        {
            throw;
        }

        const auto& base = record(instance->source);
        const auto template_bytes = read_registered_source(repository_, base, jobs, sinks);
        const auto decoded = ui_content::parse_material_xml({template_bytes, base.source.path});
        const auto* source = std::get_if<ui_content::material_template>(&decoded);
        if (!source)
        {
            throw std::invalid_argument("A material override requires a complete template");
        }

        state.parent = instance->source;
        state.inherited = source->defaults;
        state.inherited_texture = source->texture;
        state.value = {source->defaults.kind, source->shader, instance->texture,
                       instance->parameters};
        (void)state.resolved();
    }

    state.shader.kind = state.value.kind;
    if (state.value.shader)
    {
        state.shader = compile(*state.value.shader, jobs, sinks);
        if (state.shader.kind != state.value.kind)
        {
            throw std::invalid_argument("Shader bindings do not match this material family");
        }
    }

    return state;
}

/// @brief Stage creation without allocating a file or catalog identity.
void material_inspector::begin(std::string destination)
{
    close();
    creation_.emplace(creation_state{.folder = std::move(destination)});
    query_.begin({});
}

/// @brief Reopen the selected asset revision and retain any matching local edits.
void material_inspector::select(assets::asset_ref asset, jobs::job_system& jobs,
                                const diagnostics::services& sinks)
{
    if (selected_ == asset)
    {
        return;
    }

    close();
    if (asset.type != assets::asset_type::material)
    {
        return;
    }

    const auto& source = record(asset);
    selected_ = asset;
    title_ = source.source.path;
    try
    {
        auto existing = edits_.find(asset);
        if (existing == edits_.end() || existing->second.revision != source.revision)
        {
            auto loaded = read(source, jobs, sinks);
            auto saved = loaded.xml();
            edits_.insert_or_assign(
                asset,
                asset_state{
                    source.source, source.revision, std::move(loaded), std::move(saved), {}});
        }

        if (const auto shader = edits_.at(asset).current.value.shader)
        {
            if (const auto failure = stale_shaders_.find(*shader); failure != stale_shaders_.end())
            {
                status_ = failure->second;
            }
        }
    }
    catch (const std::exception& error)
    {
        status_ = error.what();
    }
}

/// @brief Retire transient controls while keeping asset-owned history.
void material_inspector::close()
{
    selected_.reset();
    creation_.reset();
    replacement_.reset();
    field_.reset();
    picker_ = picker::none;
    page_ = 0;
    status_.clear();
}

/// @brief Report which panel owns the creation controls.
bool material_inspector::creating() const noexcept
{
    return creation_.has_value();
}

/// @brief Report whether a selected material occupies the Inspector.
bool material_inspector::visible() const noexcept
{
    return selected_.has_value();
}

/// @brief Use the resolved material so overrides can open their inherited source.
std::optional<assets::asset_ref> material_inspector::active_shader() const
{
    const auto* state = current();
    return state ? state->current.value.shader : std::nullopt;
}

/// @brief Read the selected editable state when available.
const material_inspector::asset_state* material_inspector::current() const noexcept
{
    if (!selected_)
    {
        return nullptr;
    }

    const auto found = edits_.find(*selected_);
    return found == edits_.end() ? nullptr : &found->second;
}

/// @brief Require a live editing state before staging a mutation.
material_inspector::asset_state& material_inspector::writable()
{
    if (!selected_ || !edits_.contains(*selected_))
    {
        throw std::invalid_argument("Select an editable material template");
    }

    return edits_.at(*selected_);
}

/// @brief Append a bounded asset edit to undo history.
void material_inspector::apply(edit_state next)
{
    auto& asset = writable();
    if (asset.undo.size() == 16)
    {
        asset.undo.erase(asset.undo.begin());
    }

    asset.undo.push_back(asset.current);
    asset.current = std::move(next);
    status_.clear();
}

/// @brief Check the catalog revision and preflight consumers before persistence.
assets::asset_ref material_inspector::save(const asset_repository::authored_publication& publish)
{
    if (!selected_)
    {
        throw std::invalid_argument("Select a shared material to save");
    }

    auto& state = writable();
    const auto& published = record(*selected_);
    if (published.revision != state.revision)
    {
        throw std::invalid_argument("Material changed in the catalog. Reopen it before saving.");
    }

    auto xml = state.current.xml();
    if (state.saved == xml)
    {
        return published.reference;
    }

    if (state.current.value.kind == ui::material_kind::texture && !state.current.texture() &&
        !repository_.dependents(published.reference).empty())
    {
        throw std::invalid_argument("A referenced sampled material must retain its texture");
    }

    const auto& edit = state.current;
    const auto ref =
        edit.parent
            ? save_material_override(repository_, state.locator,
                                     {*edit.parent, edit.value.parameters, edit.value.texture},
                                     published.reference, publish)
            : save_material_asset(repository_, state.locator, edit.value, published.reference,
                                  publish);
    state.revision = record(ref).revision;
    state.saved = std::move(xml);
    status_ = "Material saved";
    return ref;
}

/// @brief Create a named asset with its chosen shader and no explicit parameter values.
assets::asset_ref material_inspector::create(jobs::job_system& jobs,
                                             const diagnostics::services& sinks)
{
    if (!creation_ || !creation_->shader)
    {
        throw std::invalid_argument("Choose a compatible shader");
    }

    auto name = std::string{creation_->name.value()};
    if (name.empty() || name.ends_with('.') ||
        name.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
            std::string::npos)
    {
        throw std::invalid_argument("Enter a portable material filename");
    }

    if (!fold_content_name(name).ends_with(".xml"))
    {
        name += ".xml";
    }

    auto shader = compile(*creation_->shader, jobs, sinks);
    auto authored = ui_content::material_edit{.kind = shader.kind, .shader = creation_->shader};
    const auto path = creation_->folder.empty() ? name : creation_->folder + "/" + name;
    const assets::source_locator target{"material", path};
    const auto ref = save_material_asset(repository_, target, authored, {});
    close();
    selected_ = ref;
    title_ = path;
    auto saved = ui_content::write_material_edit_xml(authored);
    edits_.insert_or_assign(ref, asset_state{target,
                                             record(ref).revision,
                                             {std::move(authored), std::move(shader)},
                                             std::move(saved),
                                             {}});
    return ref;
}

/// @brief Filter registered shader or texture candidates.
std::vector<asset_row> material_inspector::choices(assets::asset_type type) const
{
    return repository_.browse(type, query_.value());
}

/// @brief Compile the replacement and stage compatible assignments for review.
void material_inspector::stage_shader(assets::asset_ref shader, jobs::job_system& jobs,
                                      const diagnostics::services& sinks)
{
    auto next = writable().current;
    if (next.parent)
    {
        throw std::invalid_argument("Change the shader on the shared template");
    }

    next.shader = compile(shader, jobs, sinks);
    next.value.shader = shader;
    next.value.kind = next.shader.kind;
    if (next.value.kind != ui::material_kind::texture)
    {
        next.value.texture.reset();
    }

    std::erase_if(next.value.parameters,
                  [&](const auto& param)
                  {
                      return !ui::valid_material_slot(next.value.kind, param.slot, param.value) ||
                             (param.slot > ui::property::material_alpha &&
                              std::ranges::find(next.shader.fields, param.slot,
                                                &ui_renderer::material_parameter::slot) ==
                                  next.shader.fields.end());
                  });
    replacement_ = std::move(next);
    picker_ = picker::migration;
}

/// @brief Replace the retained shader only if the accepted source still matches its family.
void material_inspector::catalog_changed(assets::asset_ref changed, jobs::job_system& jobs,
                                         const diagnostics::services& sinks)
{
    stale_shaders_.erase(changed);
    auto* state = current();
    if (!state || state->current.value.shader != changed)
    {
        return;
    }

    try
    {
        auto shader = compile(*state->current.value.shader, jobs, sinks);
        if (shader.kind != state->current.value.kind)
        {
            throw std::invalid_argument("Replacement source uses a different material family");
        }

        writable().current.shader = std::move(shader);
        status_.clear();
    }
    catch (const std::exception& error)
    {
        stale(changed, error.what());
    }
}

/// @brief Mark the retained preview stale after a failed source edit.
void material_inspector::stale(assets::asset_ref shader, std::string diagnostic)
{
    auto message = "Preview stale. " + std::move(diagnostic);
    if (const auto* state = current(); state && state->current.value.shader == shader)
    {
        status_ = message;
    }

    stale_shaders_.insert_or_assign(shader, std::move(message));
}

} // namespace atlas::editor
