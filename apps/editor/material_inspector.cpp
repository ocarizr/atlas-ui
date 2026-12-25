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
std::optional<ui::material_style> material_inspector::edit_state::resolved() const
{
    return ui::try_resolve_material(parent ? inherited : ui::material_style{.kind = value.kind},
                                    value.parameters);
}

/// @brief Find the live typed record without borrowing a stale path.
const assets::asset_record* material_inspector::record(assets::asset_ref asset) const
{
    const auto& records = repository_.snapshot().document().records;
    const auto found = std::ranges::find(records, asset, &assets::asset_record::reference);
    if (found == records.end())
    {
        return nullptr;
    }

    return &*found;
}

/// @brief Compile accepted HLSL and describe its supported fixed binding family.
std::optional<material_inspector::shader_state>
material_inspector::compile(assets::asset_ref shader, jobs::job_system& jobs,
                            const diagnostics::services& sinks) const
{
    const auto* entry = record(shader);
    if (!entry)
    {
        return {};
    }

    auto source = read_registered_source(repository_, *entry, jobs, sinks);
    if (source.starts_with("\xef\xbb\xbf"))
    {
        source.erase(0, 3);
    }

    shader_state result;
    result.key = preview_shader_key.fetch_sub(1, std::memory_order_relaxed);
    result.source = std::make_shared<const std::string>(std::move(source));
    for (const auto kind : {ui::material_kind::shape, ui::material_kind::texture})
    {
        auto reflected =
            ui_renderer::reflect_material_parameters({result.key, kind, *result.source});
        if (auto* fields = reflected.value_if())
        {
            result.kind = kind;
            result.fields = std::move(*fields);
            return result;
        }
    }

    return std::nullopt;
}

/// @brief Resolve an editable asset and any inherited template without flattening assignments.
std::optional<material_inspector::edit_state>
material_inspector::read(const assets::asset_record& asset, jobs::job_system& jobs,
                         const diagnostics::services& sinks) const
{
    edit_state state;
    const auto bytes = read_registered_source(repository_, asset, jobs, sinks);
    if (auto edit = ui_content::parse_material_edit_xml({bytes, asset.source.path}))
    {
        state.value = std::move(*edit);
    }
    else
    {
        const auto runtime = ui_content::parse_material_xml({bytes, asset.source.path});
        const auto* instance =
            std::get_if<ui_content::material_instance>(runtime ? &*runtime : nullptr);
        if (!instance)
        {
            return {};
        }

        const auto* parent = record(instance->source);
        if (!parent)
        {
            return {};
        }

        const auto& base = *parent;
        const auto template_bytes = read_registered_source(repository_, base, jobs, sinks);
        const auto decoded = ui_content::parse_material_xml({template_bytes, base.source.path});
        const auto* source =
            std::get_if<ui_content::material_template>(decoded ? &*decoded : nullptr);
        if (!source)
        {
            return {};
        }

        state.parent = instance->source;
        state.inherited = source->defaults;
        state.inherited_texture = source->texture;
        state.value = {source->defaults.kind, source->shader, instance->texture,
                       instance->parameters};
        if (!state.resolved())
        {
            return {};
        }
    }

    state.shader.kind = state.value.kind;
    if (state.value.shader)
    {
        auto compiled = compile(*state.value.shader, jobs, sinks);
        if (!compiled || compiled->kind != state.value.kind)
        {
            return std::nullopt;
        }

        state.shader = std::move(*compiled);
    }

    return state;
}

/// @brief Stage creation without allocating a file or catalog identity.
void material_inspector::begin(std::string destination)
{
    close();
    creation_.emplace(creation_state{.folder = std::move(destination)});
    query_.clear();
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

    const auto* found = record(asset);
    if (!found)
    {
        status_ = "Material unavailable";
        return;
    }

    const auto& source = *found;
    selected_ = asset;
    title_ = source.source.path;
    auto existing = edits_.find(asset);
    if (existing == edits_.end() || existing->second.revision != source.revision)
    {
        auto loaded = read(source, jobs, sinks);
        if (!loaded)
        {
            status_ = "Shader bindings do not match this material family";
            return;
        }

        auto saved = loaded->xml();
        if (saved.empty())
        {
            status_ = "Invalid material";
            return;
        }

        edits_.insert_or_assign(
            asset,
            asset_state{source.source, source.revision, std::move(*loaded), std::move(saved), {}});
    }

    if (const auto shader = edits_.at(asset).current.value.shader)
    {
        if (const auto failure = stale_shaders_.find(*shader); failure != stale_shaders_.end())
        {
            status_ = failure->second;
        }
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
material_inspector::asset_state* material_inspector::writable()
{
    if (!selected_ || !edits_.contains(*selected_))
    {
        status_ = "Select an editable material template";
        return nullptr;
    }

    return &edits_.at(*selected_);
}

/// @brief Append a bounded asset edit to undo history.
void material_inspector::apply(edit_state next)
{
    auto* selected = writable();
    if (!selected)
    {
        return;
    }

    auto& asset = *selected;
    if (asset.undo.size() == 16)
    {
        asset.undo.erase(asset.undo.begin());
    }

    asset.undo.push_back(asset.current);
    asset.current = std::move(next);
    status_.clear();
}

/// @brief Check the catalog revision and preflight consumers before persistence.
std::optional<assets::asset_ref>
material_inspector::save(const asset_repository::authored_publication& publish)
{
    if (!selected_)
    {
        status_ = "Select a shared material to save";
        return {};
    }

    auto* selected = writable();
    if (!selected)
    {
        return {};
    }

    auto& state = *selected;
    const auto* entry = record(*selected_);
    if (!entry)
    {
        status_ = "Material unavailable";
        return {};
    }

    const auto& published = *entry;
    if (published.revision != state.revision)
    {
        status_ = "Material changed in the catalog. Reopen it before saving.";
        return {};
    }

    auto xml = state.current.xml();
    if (xml.empty())
    {
        status_ = "Invalid material";
        return {};
    }

    if (state.saved == xml)
    {
        return published.reference;
    }

    if (state.current.value.kind == ui::material_kind::texture && !state.current.texture() &&
        !repository_.dependents(published.reference).empty())
    {
        status_ = "A referenced sampled material must retain its texture";
        return {};
    }

    const auto& edit = state.current;
    const auto ref =
        edit.parent
            ? save_material_override(repository_, state.locator,
                                     {*edit.parent, edit.value.parameters, edit.value.texture},
                                     published.reference, publish)
            : save_material_asset(repository_, state.locator, edit.value, published.reference,
                                  publish);
    const auto* changed = ref ? record(*ref) : nullptr;
    if (!changed)
    {
        status_ = "Could not save material";
        return {};
    }

    state.revision = changed->revision;
    state.saved = std::move(xml);
    status_ = "Material saved";
    return ref;
}

/// @brief Create a named asset with its chosen shader and no explicit parameter values.
std::optional<assets::asset_ref> material_inspector::create(jobs::job_system& jobs,
                                                            const diagnostics::services& sinks)
{
    if (!creation_ || !creation_->shader)
    {
        status_ = "Choose a compatible shader";
        return {};
    }

    auto name = std::string{creation_->name.value()};
    if (name.empty() || name.ends_with('.') ||
        name.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
            std::string::npos)
    {
        status_ = "Enter a portable material filename";
        return {};
    }

    if (!fold_content_name(name).ends_with(".xml"))
    {
        name += ".xml";
    }

    auto shader = compile(*creation_->shader, jobs, sinks);
    if (!shader)
    {
        status_ = "Choose a compatible shader";
        return std::nullopt;
    }

    auto authored = ui_content::material_edit{.kind = shader->kind, .shader = creation_->shader};
    const auto path = creation_->folder.empty() ? name : creation_->folder + "/" + name;
    const assets::source_locator target{"material", path};
    const auto ref = save_material_asset(repository_, target, authored, {});
    const auto* entry = ref ? record(*ref) : nullptr;
    if (!entry)
    {
        status_ = "Could not create material";
        return {};
    }

    close();
    selected_ = ref;
    title_ = path;
    auto saved = ui_content::write_material_edit_xml(authored);
    edits_.insert_or_assign(*ref, asset_state{target,
                                              entry->revision,
                                              {std::move(authored), std::move(*shader)},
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
    const auto* selected = writable();
    if (!selected)
    {
        return;
    }

    auto next = selected->current;
    if (next.parent)
    {
        status_ = "Change the shader on the shared template";
        return;
    }

    auto compiled = compile(shader, jobs, sinks);
    if (!compiled)
    {
        status_ = "Choose a compatible shader";
        return;
    }

    next.shader = std::move(*compiled);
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

    auto shader = compile(*state->current.value.shader, jobs, sinks);
    if (!shader || shader->kind != state->current.value.kind)
    {
        stale(changed, "Replacement source uses a different material family");
        return;
    }

    writable()->current.shader = std::move(*shader);
    status_.clear();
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
