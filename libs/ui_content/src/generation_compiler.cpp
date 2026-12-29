/** @file @brief Compile typed widget documents once and keep runtime generation free of storage
 * reads. */
#include "generation_compiler.hpp"
#include "document_validation.hpp"
#include "routes.hpp"
#include "storage.hpp"
#include <atlas/mvvm_content/document.hpp>

namespace atlas::ui_content::detail
{
/// @brief Index exact prepared/native widget revisions and load each referenced template once.
generation_compiler::generation_compiler(const document& source, const construction& options,
                                         const model_map& models,
                                         std::shared_ptr<generation_control> control)
    : materials(options), source_(source), options_(options), control_(std::move(control))
{
    std::map<assets::asset_ref, prepared_widget> prepared;
    if (options.widgets.size() > 64)
    {
        return;
    }

    for (const auto& widget : options.widgets)
    {
        if (widget.source.type != assets::asset_type::widget || !widget.revision || !widget.value ||
            !prepared.emplace(widget.source, widget).second)
        {
            return;
        }
    }

    for (const auto& node : source.elements)
    {
        depths_.emplace(node.id, node.parent.empty() ? 1 : depths_.at(node.parent) + 1);
        if (node.script)
        {
            registered_.insert(node.script->source.id);
        }
    }

    if (options.activate_widget_behavior && source.script)
    {
        registered_.insert(source.script->script.source.id);
    }

    for (const auto& context : source.models)
    {
        schemas_.emplace(context.source, models.at(context.name)->description());
        dependencies.emplace(context.source, options.storage.stamp(context.source));
    }

    for (const auto reference : widget_sources(source))
    {
        const auto stamp = options.storage.stamp(reference);
        if (!options.storage.accepts(stamp))
        {
            return;
        }

        dependencies.emplace(reference, stamp);
        const auto found = prepared.find(reference);
        if (found != prepared.end() && found->second.revision != stamp.revision)
        {
            return;
        }

        auto value = found == prepared.end() ? load(reference, options) : *found->second.value;
        if (!value || !validate(*value))
        {
            return;
        }

        if (!options.activate_widget_behavior)
        {
            value->script.reset();
        }

        if (!validate_presentation(value->presentation, assets::asset_type::widget))
        {
            return;
        }

        if (value->focus_input)
        {
            return;
        }

        widgets_.emplace(reference, std::move(*value));
    }

    valid_ = materials.valid();
}

/// @brief Return the retained schema only after the model can be loaded.
const mvvm::schema* generation_compiler::model_schema(assets::asset_ref source)
{
    if (const auto found = schemas_.find(source); found != schemas_.end())
    {
        return &found->second;
    }

    const auto metadata = options_.storage.try_describe(source);
    if (!metadata.has_value())
    {
        return nullptr;
    }

    const auto& info = *metadata.value_if();
    dependencies.emplace(source, options_.storage.stamp(source));
    for (const auto& prepared : options_.model_schemas)
    {
        if (prepared.source != source)
        {
            continue;
        }

        if (!prepared.value || prepared.revision != info.revision)
        {
            return {};
        }

        return &schemas_.emplace(source, *prepared.value).first->second;
    }

    const mvvm_content::content_limits limits;
    const auto bytes = acquire(info, limits.max_bytes, options_);
    if (!bytes)
    {
        return nullptr;
    }

    const auto parsed = mvvm_content::try_parse_xml(*bytes, limits, options_.diagnostics);
    if (!parsed.has_value())
    {
        return nullptr;
    }

    auto compiled = mvvm::try_compile(*parsed.value_if(), limits.schema, options_.diagnostics);
    if (!compiled.has_value())
    {
        return nullptr;
    }

    return &schemas_.emplace(source, std::move(*compiled.value_if())).first->second;
}

/// @brief Admit source shape and scoped event count for every independent instance.
std::shared_ptr<compiled_entry> generation_compiler::compile_source(const element& host,
                                                                    assets::asset_ref source)
{
    if (!valid_ || !widgets_.contains(source))
    {
        return nullptr;
    }

    auto output = std::make_shared<compiled_entry>();
    output->value = widgets_.at(source);
    output->control = control_;
    output->palette = options_.palette;
    output->dispatch = options_.dispatch_event;
    output->dispatch_entry = options_.dispatch_entry_event;
    output->animate = options_.activate_widget_behavior;
    if (output->value.elements.size() > options_.generation.max_nodes_per_cell)
    {
        return {};
    }

    std::map<std::string, std::size_t, std::less<>> depth;
    std::size_t events = 0;
    for (const auto& node : output->value.elements)
    {
        const auto current = node.parent.empty() ? 1 : depth.at(node.parent) + 1;
        depth.emplace(node.id, current);
        if (depths_.at(host.id) + current > max_depth)
        {
            return {};
        }

        events += node.events.size();
    }

    if (events > options_.generation.max_events_per_cell)
    {
        return {};
    }

    return output;
}

/// @brief Preflight the typed item contract before constructing any collection cells.
std::shared_ptr<compiled_entry>
generation_compiler::compile(const element& host, const generation_definition& generation,
                             const mvvm::schema& schema, mvvm::collection_handle collection)
{
    const auto alias = std::ranges::find(source_.entry_templates, generation.entry_template,
                                         &entry_template_reference::name);
    if (alias == source_.entry_templates.end())
    {
        return {};
    }

    auto output = compile_source(host, alias->source);
    if (!output)
    {
        return {};
    }

    const auto& item_context = output->value.item_context;
    if (item_context)
    {
        for (const auto& field : item_context->fields)
        {
            if (schema.item_type(schema.item_field(collection, field.name)) != field.type)
            {
                return {};
            }
        }
    }

    for (const auto& node : output->value.elements)
    {
        for (const auto& property : node.item_properties)
        {
            compiled_item_property value{node.id, property.binding.target, {}};
            if (!property.presence)
            {
                value.binding.emplace(schema, collection, property.binding, property.absent);
                if (!value.binding->valid())
                {
                    return {};
                }
            }

            output->properties.push_back(std::move(value));
        }
    }

    return prepare(*output, output->value) ? output : nullptr;
}

/// @brief A standalone placement cannot supply a generated record or presence context.
std::shared_ptr<compiled_entry> generation_compiler::compile_placement(const element& host,
                                                                       assets::asset_ref widget)
{
    auto output = compile_source(host, widget);
    if (!output || output->value.item_context)
    {
        return {};
    }

    output->standalone = true;
    return prepare(*output, output->value) ? output : nullptr;
}

/// @brief Validate entry-local bindings against the models selected for this template.
namespace
{
/// @brief Reject a missing source, invalid conversion or absent entry dispatcher.
bool valid_entry_routes(const compiled_entry& output, const element& node)
{
    for (const auto& property : node.properties)
    {
        const auto model =
            std::ranges::find(output.models, property.model, &entry_model_spec::name);
        if (model == output.models.end())
        {
            return false;
        }

        const auto field = model->schema.field(property.binding.source);
        if (!field.schema)
        {
            return false;
        }

        if (!ui_mvvm::convert_property(model->schema.describe().fields.at(field.index).initial,
                                       property.binding.target))
        {
            return false;
        }
    }

    for (const auto& event : node.events)
    {
        if (!event.context.empty() && !output.dispatch_entry)
        {
            return false;
        }
    }

    return true;
}

/// @brief Materialize shared defaults once for all placements of this widget.
bool prepare_typography(element& node, compiled_entry& output, material_sources& materials)
{
    if (node.text_box && node.text_box->preset)
    {
        auto styled = materials.typography(*node.text_box);
        if (!styled)
        {
            return false;
        }

        node.text_box->options = std::move(*styled);
        node.text_box->preset.reset();
    }

    if (node.text_box && node.text_box->font)
    {
        output.fonts.emplace(node.id, materials.font(node));
    }

    return true;
}
} // namespace

/// @brief Prepare the model schemas and only accept matching factory revisions.
bool generation_compiler::prepare_models(compiled_entry& output, const document& source)
{
    for (const auto& context : source.models)
    {
        const auto* schema = model_schema(context.source);
        if (!schema)
        {
            return false;
        }

        model_factory factory = nullptr;
        for (const auto& prepared : options_.factories)
        {
            if (prepared.source != context.source)
            {
                continue;
            }

            if (prepared.revision != options_.storage.describe(context.source).revision ||
                !prepared.make)
            {
                return false;
            }

            factory = prepared.make;
        }

        output.models.push_back({context.name, *schema, factory});
    }

    return true;
}

/// @brief Resolve resource identity and scalar model protocols before any factory publication.
bool generation_compiler::prepare(compiled_entry& output, const document& source)
{
    if (!prepare_models(output, source))
    {
        return false;
    }

    output.colors.resize(source.elements.size());
    const auto palette = output.palette ? output.palette->snapshot() : nullptr;
    for (std::size_t i = 0; i < source.elements.size(); ++i)
    {
        auto& node = output.value.elements[i];
        if (!prepare_typography(node, output, materials))
        {
            return false;
        }

        auto texture = node.texture;
        if (node.material)
        {
            const auto* resolved = materials.resolve(*node.material);
            if (!resolved)
            {
                return false;
            }

            node.paint.material = resolved->style;
            texture = resolved->texture;
        }

        if (texture)
        {
            const auto stamp = options_.storage.stamp(*texture);
            if (!options_.storage.accepts(stamp))
            {
                return false;
            }

            dependencies.emplace(*texture, stamp);
        }

        output.textures.push_back(texture);
        if (!node.color_key.empty() || !node.material_color_key.empty())
        {
            if (!palette)
            {
                return false;
            }

            if (!node.color_key.empty())
            {
                output.colors[i].first = palette->try_find(node.color_key);
                if (!output.colors[i].first)
                {
                    return false;
                }
            }

            if (!node.material_color_key.empty())
            {
                output.colors[i].second = palette->try_find(node.material_color_key);
                if (!output.colors[i].second)
                {
                    return false;
                }
            }
        }

        if (!valid_entry_routes(output, node))
        {
            return false;
        }

        if (node.script)
        {
            const auto stamp = options_.storage.stamp(node.script->source);
            dependencies.emplace(node.script->source, stamp);
            if (!register_behavior_source(node.script->source, *control_->domain, registered_,
                                          options_))
            {
                return false;
            }
        }
    }

    if (const auto& behavior = output.value.script)
    {
        const auto reference = behavior->script.source;
        dependencies.emplace(reference, options_.storage.stamp(reference));
        if (!register_behavior_source(reference, *control_->domain, registered_, options_))
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail
