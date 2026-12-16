/** @file @brief Versioned template aliases, item contracts and capacity authoring. */
#include "generation_xml.hpp"

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Construct a typed zero solely to select the strict attribute codec.
mvvm::value initial(mvvm::value_type type)
{
    switch (type)
    {
        case mvvm::value_type::boolean:
            return false;
        case mvvm::value_type::integer:
            return std::int64_t{0};
        case mvvm::value_type::number:
            return 0.0;
        case mvvm::value_type::text:
            return std::string{};
    }

    throw std::invalid_argument("invalid item field type");
}

/// @brief Field contracts declare required names/types without providing per-instance data.
void context_fields(pugi::xml_node node, item_context_definition& context, bool reading)
{
    fields header{node, reading};
    header.value("name", context.name, true);
    header.finish();
    if (reading)
    {
        for (auto child : node.children())
        {
            if (child.type() == pugi::node_comment)
            {
                continue;
            }

            if (child.type() != pugi::node_element || std::string_view{child.name()} != "field" ||
                context.fields.size() >= 4096)
            {
                throw std::invalid_argument("unexpected item contract field or limit exceeded");
            }

            mvvm::parameter_definition field{};
            fields xml{child, true};
            xml.value("name", field.name, true);
            if (!child.attribute("type"))
            {
                throw std::invalid_argument("missing item contract type");
            }

            xml.choice("type", field.type, std::array{"boolean", "integer", "number", "text"});
            xml.finish();
            expect_empty(child);
            context.fields.push_back(std::move(field));
        }
    }
    else
    {
        for (auto field : context.fields)
        {
            fields xml{node.append_child("field"), false};
            xml.value("name", field.name);
            xml.choice("type", field.type, std::array{"boolean", "integer", "number", "text"});
        }
    }
}
} // namespace

/// @brief Generation is opted into by semantic descriptors, not a redundant version field.
bool has_generation(const document& source)
{
    return source.item_context || !source.entry_templates.empty() ||
           std::ranges::any_of(source.elements,
                               [](const auto& node)
                               {
                                   return node.generation || !node.item_properties.empty();
                               });
}

/// @brief Read contracts before elements so declaration order cannot change absent-value typing.
void read_generation_document(pugi::xml_node root, document& source)
{
    for (auto node : root.children())
    {
        const std::string_view name = node.name();
        if (node.type() != pugi::node_element ||
            (name != "entry-template" && name != "item-context"))
        {
            continue;
        }

        if (std::string_view{root.attribute("version").value()} != "3" &&
            std::string_view{root.attribute("version").value()} != "4" &&
            std::string_view{root.attribute("version").value()} != "5" &&
            std::string_view{root.attribute("version").value()} != "6")
        {
            throw std::invalid_argument("generation declarations require UI XML version 3");
        }

        if (name == "item-context")
        {
            if (source.item_context)
            {
                throw std::invalid_argument("duplicate widget item context");
            }

            context_fields(node, source.item_context.emplace(), true);
        }
        else
        {
            if (source.entry_templates.size() == 64)
            {
                throw std::invalid_argument("entry template limit exceeded");
            }

            auto& alias = source.entry_templates.emplace_back();
            fields xml{node, true};
            xml.value("name", alias.name, true);
            xml.reference("asset", alias.source, assets::asset_type::widget);
            xml.finish();
            expect_empty(node);
        }
    }
}

/// @brief Only virtual policies change canonical generation and prepared wire versions.
bool has_virtual_generation(const document& source)
{
    return std::ranges::any_of(source.elements,
                               [](const auto& node)
                               {
                                   return node.generation &&
                                          node.generation->policy.virtualization.has_value();
                               });
}

/// @brief Canonical declarations retain their independent namespaces.
void write_generation_document(pugi::xml_node root, const document& source)
{
    if (source.item_context)
    {
        auto context = *source.item_context;
        context_fields(root.append_child("item-context"), context, false);
    }

    for (auto alias : source.entry_templates)
    {
        fields xml{root.append_child("entry-template"), false};
        xml.value("name", alias.name);
        xml.reference("asset", alias.source, assets::asset_type::widget);
    }
}

/// @brief Fixed count and empty policy are explicit; dynamic count cannot carry stale fixed state.
void generation_fields(fields& xml, generation_definition& source)
{
    xml.value("template", source.entry_template, true);
    xml.value("model", source.model, true);
    xml.value("collection", source.collection, true);
    if (xml.reading() && (!xml.node().attribute("capacity") || !xml.node().attribute("empty")))
    {
        throw std::invalid_argument("generation requires capacity and empty policy");
    }

    xml.choice("capacity", source.policy.capacity, std::array{"dynamic", "fixed"});
    if (source.policy.capacity == generation_capacity::fixed)
    {
        xml.value("count", source.policy.count, true);
    }

    xml.choice("empty", source.policy.empty, std::array{"available", "explicit"});
    if ((xml.reading() && xml.node().attribute("virtual")) ||
        (!xml.reading() && source.policy.virtualization))
    {
        std::string mode = "vertical";
        xml.value("virtual", mode, true);
        if (mode != "vertical")
        {
            throw std::invalid_argument("only vertical generation virtualization is supported");
        }

        if (xml.reading())
        {
            source.policy.virtualization.emplace();
        }

        if (!source.policy.virtualization)
        {
            throw std::logic_error("missing virtual extent descriptor");
        }

        auto& options = *source.policy.virtualization;
        xml.optional("row-height", options.height, options.height > 0);
        xml.optional("height-field", options.height_field, !options.height_field.empty());
        xml.optional("empty-height", options.empty_height, options.empty_height > 0);
        xml.value("overscan", options.overscan);
    }
}

/// @brief Decode absent scalars through the declared field type rather than inferring from text.
bool read_item_binding(pugi::xml_node node, element& target, const item_context_definition* context)
{
    const std::string_view name = node.name();
    if (name != "bind-item" && name != "bind-present")
    {
        return false;
    }

    if (!context || target.item_properties.size() == 4)
    {
        throw std::invalid_argument("item binding needs a bounded widget context");
    }

    auto& binding = target.item_properties.emplace_back();
    binding.presence = name == "bind-present";
    fields xml{node, true};
    xml.value("context", binding.context, true);
    if (!node.attribute("property"))
    {
        throw std::invalid_argument("missing item binding property");
    }

    xml.choice("property", binding.binding.target,
               std::array{"width", "height", "opacity", "visible"});
    if (!binding.presence)
    {
        xml.value("field", binding.binding.source, true);
        xml.choice("mode", binding.binding.mode, std::array{"one-way", "two-way"});
        const auto found = std::ranges::find(context->fields, binding.binding.source,
                                             &mvvm::parameter_definition::name);
        if (found == context->fields.end())
        {
            throw std::invalid_argument("unknown widget item field");
        }

        binding.absent = initial(found->type);
        std::visit(
            [&xml](auto& value)
            {
                xml.value("absent", value, true);
            },
            binding.absent);
    }

    xml.finish();
    expect_empty(node);
    return true;
}

/// @brief Preserve exact native absent variants when persisting the widget contract.
void write_item_bindings(pugi::xml_node node, const element& source)
{
    for (auto binding : source.item_properties)
    {
        fields xml{node.append_child(binding.presence ? "bind-present" : "bind-item"), false};
        xml.value("context", binding.context);
        xml.choice("property", binding.binding.target,
                   std::array{"width", "height", "opacity", "visible"});
        if (!binding.presence)
        {
            xml.value("field", binding.binding.source);
            xml.choice("mode", binding.binding.mode, std::array{"one-way", "two-way"});
            std::visit(
                [&xml](auto& value)
                {
                    xml.value("absent", value);
                },
                binding.absent);
        }
    }
}
} // namespace atlas::ui_content::detail
