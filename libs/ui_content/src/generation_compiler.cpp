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
        throw std::invalid_argument("prepared widget limit exceeded");
    }

    for (const auto& widget : options.widgets)
    {
        if (widget.source.type != assets::asset_type::widget || !widget.revision || !widget.value ||
            !prepared.emplace(widget.source, widget).second)
        {
            throw std::invalid_argument("invalid or duplicate prepared widget");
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
        dependencies.emplace(reference, stamp);
        const auto found = prepared.find(reference);
        if (found != prepared.end() && found->second.revision != stamp.revision)
        {
            throw std::invalid_argument("stale prepared entry widget revision");
        }

        auto value = found == prepared.end() ? load(reference, options) : *found->second.value;
        validate(value);
        if (!options.activate_widget_behavior)
        {
            value.script.reset();
        }

        validate_presentation(value.presentation, assets::asset_type::widget);
        if (value.focus_input)
        {
            throw std::invalid_argument(
                "entry widgets use host-global focus input and local scopes");
        }

        widgets_.emplace(reference, std::move(value));
    }
}

/// @brief Resolve immutable schemas without constructing extra entry-local model instances.
const mvvm::schema& generation_compiler::model_schema(assets::asset_ref source)
{
    if (const auto found = schemas_.find(source); found != schemas_.end())
    {
        return found->second;
    }

    const auto info = options_.storage.describe(source);
    dependencies.emplace(source, options_.storage.stamp(source));
    for (const auto& prepared : options_.model_schemas)
    {
        if (prepared.source != source)
        {
            continue;
        }

        if (!prepared.value || prepared.revision != info.revision)
        {
            throw std::invalid_argument("stale prepared entry model schema");
        }

        return schemas_.emplace(source, *prepared.value).first->second;
    }

    const mvvm_content::content_limits limits;
    const auto bytes = acquire(info, limits.max_bytes, options_);
    return schemas_
        .emplace(source, mvvm::compile(mvvm_content::parse_xml(bytes, limits, options_.diagnostics),
                                       limits.schema, options_.diagnostics))
        .first->second;
}

/// @brief Admit source shape and scoped event count for every independent instance.
std::shared_ptr<compiled_entry> generation_compiler::compile_source(const element& host,
                                                                    assets::asset_ref source)
{
    auto output = std::make_shared<compiled_entry>();
    output->value = widgets_.at(source);
    output->control = control_;
    output->palette = options_.palette;
    output->dispatch = options_.dispatch_event;
    output->dispatch_entry = options_.dispatch_entry_event;
    output->animate = options_.activate_widget_behavior;
    if (output->value.elements.size() > options_.generation.max_nodes_per_cell)
    {
        throw std::overflow_error("entry template node admission exhausted");
    }

    std::map<std::string, std::size_t, std::less<>> depth;
    std::size_t events = 0;
    for (const auto& node : output->value.elements)
    {
        const auto current = node.parent.empty() ? 1 : depth.at(node.parent) + 1;
        depth.emplace(node.id, current);
        if (depths_.at(host.id) + current > max_depth)
        {
            throw std::overflow_error("entry template ancestry admission exhausted");
        }

        events += node.events.size();
    }

    if (events > options_.generation.max_events_per_cell)
    {
        throw std::overflow_error("entry template event admission exhausted");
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
    auto output = compile_source(host, alias->source);
    const auto& item_context = output->value.item_context;
    if (item_context)
    {
        for (const auto& field : item_context->fields)
        {
            if (schema.item_type(schema.item_field(collection, field.name)) != field.type)
            {
                throw std::invalid_argument("entry item contract type mismatch: " + field.name);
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
            }

            output->properties.push_back(std::move(value));
        }
    }

    prepare(*output, output->value);
    return output;
}

/// @brief A standalone placement cannot supply a generated record or presence context.
std::shared_ptr<compiled_entry> generation_compiler::compile_placement(const element& host,
                                                                       assets::asset_ref widget)
{
    auto output = compile_source(host, widget);
    if (output->value.item_context)
    {
        throw std::invalid_argument("widget requires a collection item: " + host.id);
    }

    output->standalone = true;
    prepare(*output, output->value);
    return output;
}

/// @brief Resolve resource identity and scalar model protocols before any factory publication.
void generation_compiler::prepare(compiled_entry& output, const document& source)
{
    for (const auto& context : source.models)
    {
        const auto& schema = model_schema(context.source);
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
                throw std::invalid_argument("stale entry model factory");
            }

            factory = prepared.make;
        }

        output.models.push_back({context.name, schema, factory});
    }

    output.colors.resize(source.elements.size());
    const auto palette = output.palette ? output.palette->snapshot() : nullptr;
    for (std::size_t i = 0; i < source.elements.size(); ++i)
    {
        auto& node = output.value.elements[i];
        auto texture = node.texture;
        if (node.material)
        {
            const auto& resolved = materials.resolve(*node.material);
            node.paint.material = resolved.style;
            texture = resolved.texture;
        }

        if (texture)
        {
            dependencies.emplace(*texture, options_.storage.stamp(*texture));
        }

        output.textures.push_back(texture);
        if (!node.color_key.empty() || !node.material_color_key.empty())
        {
            if (!palette)
            {
                throw std::invalid_argument("entry semantic colors require a palette context");
            }

            if (!node.color_key.empty())
            {
                output.colors[i].first = palette->find(node.color_key);
            }

            if (!node.material_color_key.empty())
            {
                output.colors[i].second = palette->find(node.material_color_key);
            }
        }

        for (const auto& property : node.properties)
        {
            const auto model =
                std::ranges::find(output.models, property.model, &entry_model_spec::name);
            const auto field = model->schema.field(property.binding.source);
            (void)ui_mvvm::convert_property(model->schema.describe().fields.at(field.index).initial,
                                            property.binding.target);
        }

        for (const auto& event : node.events)
        {
            if (!event.context.empty() && !output.dispatch_entry)
            {
                throw std::invalid_argument("entry model events require a scoped event dispatcher");
            }
        }

        if (node.script)
        {
            const auto stamp = options_.storage.stamp(node.script->source);
            dependencies.emplace(node.script->source, stamp);
            register_behavior_source(node.script->source, *control_->domain, registered_, options_);
        }
    }

    if (const auto& behavior = output.value.script)
    {
        const auto reference = behavior->script.source;
        dependencies.emplace(reference, options_.storage.stamp(reference));
        register_behavior_source(reference, *control_->domain, registered_, options_);
    }
}
} // namespace atlas::ui_content::detail
