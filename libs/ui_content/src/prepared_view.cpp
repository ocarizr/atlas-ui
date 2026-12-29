/** @file @brief Resolve the typed prepared view closure through the storage boundary. */
#include "document_validation.hpp"
#include "material_validation.hpp"
#include "prepared_binary.hpp"
#include "storage.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/mvvm_content/document.hpp>
#include <map>
#include <ranges>
#include <set>

namespace atlas::ui_content
{
namespace
{
using dependency_set = std::set<assets::asset_ref>; ///< Sorted exact authoring references.

/// @brief Require a supported UI or material asset identity before storage admission.
bool valid_type(assets::asset_ref source, assets::asset_type expected)
{
    if (expected == assets::asset_type::ui ? !assets::is_ui(source.type) : source.type != expected)
    {
        return false;
    }

    return assets::try_format_id(source.id).has_value();
}

/// @brief Collect the exact template chain and check sparse values against its shader kind.
template <class Lookup>
bool collect_material(dependency_set& closure, assets::asset_ref source, const Lookup& lookup)
{
    if (!closure.insert(source).second)
    {
        return true;
    }

    const auto* value = lookup(source);
    if (!value)
    {
        return false;
    }

    const auto* sparse = std::get_if<material_instance>(value);
    const auto* inherited = sparse ? lookup(sparse->source) : value;
    const auto* base = std::get_if<material_template>(inherited);
    if (!base)
    {
        return false;
    }

    if (sparse)
    {
        closure.insert(sparse->source);
        if (!ui::try_resolve_material(base->defaults, sparse->parameters))
        {
            return false;
        }

        if (sparse->texture)
        {
            if (base->defaults.kind != ui::material_kind::texture)
            {
                return false;
            }

            closure.insert(*sparse->texture);
        }
    }

    if (base->texture)
    {
        closure.insert(*base->texture);
    }

    if (base->shader)
    {
        closure.insert(*base->shader);
    }

    return true;
}

/// @brief Validate inline paint before adding the element's external references.
template <class Lookup>
bool collect_element(dependency_set& closure, const element& node, const Lookup& material)
{
    if (node.script)
    {
        closure.insert(node.script->source);
    }

    if (node.text_box && node.text_box->preset)
    {
        closure.insert(node.text_box->preset->source);
    }

    if (node.text_box && node.text_box->font)
    {
        closure.insert(*node.text_box->font);
    }

    if (node.texture)
    {
        closure.insert(*node.texture);
    }

    if (node.paint.material)
    {
        if (!ui::valid_material(*node.paint.material))
        {
            return false;
        }

        if ((node.paint.material->kind == ui::material_kind::texture) != node.texture.has_value())
        {
            return false;
        }
    }

    if (node.material)
    {
        if (!collect_material(closure, *node.material, material))
        {
            return false;
        }
    }

    return true;
}

/// @brief Reuse decoded template records while resolving each dependency through the streamer.
const material_document* find_material(std::map<assets::asset_ref, material_document>& materials,
                                       assets::asset_ref ref, const construction& options)
{
    if (const auto found = materials.find(ref); found != materials.end())
    {
        return &found->second;
    }

    const auto metadata = options.storage.try_describe(ref);
    const auto id = assets::try_format_id(ref.id);
    if (!metadata.has_value() || !id.has_value())
    {
        return nullptr;
    }

    const auto bytes = detail::acquire(*metadata.value_if(), detail::max_material_bytes, options);
    if (!bytes)
    {
        return nullptr;
    }

    auto parsed = parse_material_xml({*bytes, *id.value_if()}, options.diagnostics);
    if (!parsed)
    {
        return nullptr;
    }

    return &materials.emplace(ref, std::move(*parsed)).first->second;
}

/// @brief Find all required typed references, preserving the model and tree authoring order.
template <class Lookup>
bool collect(dependency_set& closure, const prepared_view& source, const Lookup& material)
{
    if (!valid_type(source.source, assets::asset_type::ui) || !detail::validate(source.view) ||
        !validate_presentation(source.view.presentation, source.source.type))
    {
        return false;
    }

    closure.insert(source.source);
    std::vector<const document*> documents{&source.view};
    const auto templates = detail::widget_sources(source.view);

    if (templates.size() != source.widgets.size())
    {
        return false;
    }

    auto expected = templates.begin();
    for (const auto& widget : source.widgets)
    {
        if (expected == templates.end() || widget.source != *expected++)
        {
            return false;
        }

        if (!valid_type(widget.source, assets::asset_type::widget) ||
            !detail::validate(widget.value) ||
            !validate_presentation(widget.value.presentation, widget.source.type))
        {
            return false;
        }

        if (!widget.value.entry_templates.empty())
        {
            return false;
        }

        closure.insert(widget.source);
        documents.push_back(&widget.value);
    }

    for (const auto* view : documents)
    {
        if (view->script)
        {
            closure.insert(view->script->script.source);
        }

        for (const auto& model : view->models)
        {
            closure.insert(model.source);
        }

        for (const auto& node : view->elements)
        {
            if (!collect_element(closure, node, material))
            {
                return false;
            }
        }
    }

    return true;
}

} // namespace

/// @brief Require the exact positive authored revision from the currently mounted catalog.
bool detail::validate_prepared_mount(std::span<const prepared_dependency> dependencies,
                                     const construction& options)
{
    for (const auto& required : dependencies)
    {
        if (options.reads.cancellation.stop_requested())
        {
            return false;
        }

        const auto info = options.storage.try_metadata(required.source);
        if (!info.has_value() || info.value_if()->stamp.revision != required.revision ||
            !options.storage.accepts(info.value_if()->stamp))
        {
            return false;
        }
    }

    return true;
}

/// @brief Match the manifest against the closure implied by the decoded records.
bool detail::validate_prepared(const prepared_view& source)
{
    if (source.dependencies.size() > max_prepared_dependencies ||
        source.materials.size() > max_prepared_materials)
    {
        return false;
    }

    std::map<assets::asset_ref, const material_document*> materials;
    std::optional<assets::asset_ref> previous;
    for (const auto& record : source.materials)
    {
        if (!valid_type(record.source, assets::asset_type::material))
        {
            return false;
        }

        if (previous && *previous >= record.source)
        {
            return false;
        }

        if (!validate_material_document(record.value))
        {
            return false;
        }

        materials.emplace(record.source, &record.value);
        previous = record.source;
    }

    dependency_set closure;
    if (!collect(closure, source,
                 [&](assets::asset_ref value) -> const material_document*
                 {
                     const auto found = materials.find(value);
                     if (found == materials.end())
                     {
                         return nullptr;
                     }

                     return found->second;
                 }))
    {
        return false;
    }

    auto models = closure | std::views::filter(
                                [](assets::asset_ref ref)
                                {
                                    return ref.type == assets::asset_type::view_model;
                                });
    if (!std::ranges::equal(source.models, models,
                            [](const auto& entry, assets::asset_ref ref)
                            {
                                return entry.source == ref && entry.value.has_value();
                            }) ||
        !std::ranges::equal(source.dependencies, closure,
                            [](const auto& record, const auto& reference)
                            {
                                return record.revision != 0 && record.source == reference;
                            }) ||
        std::ranges::any_of(materials,
                            [&](const auto& item)
                            {
                                return !closure.contains(item.first);
                            }))
    {
        return false;
    }

    return true;
}

/// @brief Prepare XML sources once through the authorized typed catalog.
std::optional<prepared_view> prepare_view(assets::asset_ref source, const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.prepared.cook", "ui.content"}};
    prepared_view result{};
    result.source = source;
    auto document = load(source, options);
    if (!document)
    {
        scope.fail();
        return std::nullopt;
    }

    result.view = std::move(*document);
    for (const auto widget : detail::widget_sources(result.view))
    {
        auto entry = load(widget, options);
        if (!entry)
        {
            scope.fail();
            return std::nullopt;
        }

        result.widgets.push_back({widget, std::move(*entry)});
    }

    std::map<assets::asset_ref, material_document> materials;
    dependency_set closure;
    if (!collect(closure, result,
                 [&](assets::asset_ref ref) -> const material_document*
                 {
                     return find_material(materials, ref, options);
                 }))
    {
        scope.fail();
        return std::nullopt;
    }

    for (const auto& ref : closure)
    {
        const auto metadata = options.storage.try_describe(ref);
        if (!metadata.has_value())
        {
            scope.fail();
            return std::nullopt;
        }

        const auto& info = *metadata.value_if();
        result.dependencies.push_back({ref, info.revision});
        if (ref.type == assets::asset_type::view_model)
        {
            const mvvm_content::content_limits limits;
            const auto bytes = detail::acquire(info, limits.max_bytes, options);
            if (!bytes)
            {
                scope.fail();
                return std::nullopt;
            }

            const auto definition =
                mvvm_content::try_parse_xml(*bytes, limits, options.diagnostics);
            if (!definition.has_value())
            {
                scope.fail();
                return std::nullopt;
            }

            auto schema =
                mvvm::try_compile(*definition.value_if(), limits.schema, options.diagnostics);
            if (!schema.has_value())
            {
                scope.fail();
                return std::nullopt;
            }

            result.models.push_back({ref, std::move(*schema.value_if())});
        }
    }

    for (auto& [ref, material] : materials)
    {
        result.materials.push_back({ref, std::move(material)});
    }

    if (!detail::validate_prepared(result) ||
        !detail::validate_prepared_mount(result.dependencies, options))
    {
        scope.fail();
        return std::nullopt;
    }

    return result;
}

/// @brief Acquire a prepared representation using the same typed identity as its XML source.
std::optional<prepared_view> load_prepared(assets::asset_ref source, const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.prepared.load", "ui.content"}};
    if (!valid_type(source, assets::asset_type::ui))
    {
        scope.fail();
        return std::nullopt;
    }

    const auto metadata = options.storage.try_describe(source);
    if (!metadata.has_value())
    {
        scope.fail();
        return std::nullopt;
    }

    const auto bytes = detail::acquire(*metadata.value_if(), detail::max_prepared_bytes, options);
    if (!bytes)
    {
        scope.fail();
        return std::nullopt;
    }

    auto result = try_decode_prepared(std::as_bytes(std::span{*bytes}));
    if (!result || result->source != source)
    {
        scope.fail();
        return std::nullopt;
    }

    return result;
}

/// @brief Feed verified material records into the existing private composition candidate.
std::unique_ptr<instance> build_prepared(const prepared_view& source, const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.prepared.build", "ui.content"}};
    if (!detail::validate_prepared(source) ||
        !detail::validate_prepared_mount(source.dependencies, options))
    {
        scope.fail();
        return {};
    }

    if (!options.materials.empty() || !options.model_schemas.empty() || !options.widgets.empty())
    {
        scope.fail();
        return {};
    }

    std::vector<prepared_material> materials;
    materials.reserve(source.materials.size());
    for (const auto& record : source.materials)
    {
        const auto match = std::ranges::lower_bound(source.dependencies, record.source, {},
                                                    &prepared_dependency::source);
        materials.push_back({record.source, match->revision, &record.value});
    }

    std::vector<prepared_model_schema> models;
    models.reserve(source.models.size());
    for (const auto& record : source.models)
    {
        const auto match = std::ranges::lower_bound(source.dependencies, record.source, {},
                                                    &prepared_dependency::source);
        if (record.value)
        {
            models.push_back({record.source, match->revision, &*record.value});
        }
    }

    auto resolved = options;
    resolved.materials = materials;
    resolved.model_schemas = models;
    std::vector<prepared_widget> widgets;
    widgets.reserve(source.widgets.size());
    for (const auto& record : source.widgets)
    {
        const auto match = std::ranges::lower_bound(source.dependencies, record.source, {},
                                                    &prepared_dependency::source);
        widgets.push_back({record.source, match->revision, &record.value});
    }

    resolved.widgets = widgets;
    auto view = instance::build(source.view, resolved);
    if (!view)
    {
        scope.fail();
    }

    return view;
}
} // namespace atlas::ui_content
