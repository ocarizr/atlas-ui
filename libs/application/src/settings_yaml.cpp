/** @file @brief Decode one bounded application YAML document and quote scalar output. */
#include <atlas/application/settings_yaml.hpp>
#include <yaml.h>

namespace atlas::application
{
namespace
{
/// @brief View the complete scalar so an embedded null cannot hide a suffix.
std::optional<std::string_view> scalar_text(const yaml_node_t* input)
{
    if (!input || input->type != YAML_SCALAR_NODE)
    {
        return std::nullopt;
    }

    const auto& value = input->data.scalar;
    return std::string_view{reinterpret_cast<const char*>(value.value), value.length};
}

/// @brief Bound alias expansion independently of the serialized size.
struct decoder
{
    yaml_document_t& document;    ///< Owns the nodes while traversing.
    std::size_t remaining = 4096; ///< Maximum expanded node count.
    std::size_t budget =
        std::size_t{1024} * 1024; ///< Maximum decoded scalar bytes, including mapping keys.

    /// @brief Read a scalar and charge its full length to the expansion budget.
    std::optional<std::string_view> text(const yaml_node_t* node)
    {
        auto value = scalar_text(node);
        if (!value || value->size() > budget)
        {
            return std::nullopt;
        }

        budget -= value->size();
        return value;
    }

    /// @brief Copy one admitted node, visiting child mappings only to the depth limit.
    bool read(yaml_value& output, const yaml_node_t* input, unsigned depth)
    {
        if (!input || !depth || !remaining)
        {
            return false;
        }

        --remaining;
        if (input->type == YAML_MAPPING_NODE)
        {
            output.type = yaml_value::kind::mapping;
            const auto& pairs = input->data.mapping.pairs;
            for (auto* pair = pairs.start; pair != pairs.top; ++pair)
            {
                const auto key = text(yaml_document_get_node(&document, pair->key));
                if (!key)
                {
                    return false;
                }

                auto [position, inserted] = output.fields.try_emplace(std::string{*key});
                if (!inserted || !read(position->second,
                                       yaml_document_get_node(&document, pair->value), depth - 1))
                {
                    return false;
                }
            }

            return true;
        }

        if (input->type == YAML_SEQUENCE_NODE)
        {
            output.type = yaml_value::kind::sequence;
            const auto& items = input->data.sequence.items;
            for (auto* item = items.start; item != items.top; ++item)
            {
                if (!read(output.items.emplace_back(), yaml_document_get_node(&document, *item),
                          depth - 1))
                {
                    return false;
                }
            }

            return true;
        }

        output.scalar = text(input);
        return output.scalar.has_value();
    }
};
} // namespace

/// @brief Find a mapping member by name.
const yaml_value* yaml_value::find(std::string_view key) const noexcept
{
    const auto field = fields.find(key);
    return field == fields.end() ? nullptr : &field->second;
}

/// @brief Require a scalar child and expose its decoded text.
std::optional<std::string_view> yaml_value::text(std::string_view key) const noexcept
{
    const auto* value = find(key);
    if (!value || !value->scalar)
    {
        return std::nullopt;
    }

    return *value->scalar;
}

/// @brief Reject empty documents, invalid YAML and trailing documents.
std::optional<yaml_value> read_yaml(std::string_view bytes)
{
    yaml_parser_t parser{};
    if (bytes.empty() || bytes.size() > std::size_t{1024} * 1024 ||
        !yaml_parser_initialize(&parser))
    {
        return std::nullopt;
    }

    yaml_parser_set_input_string(&parser, reinterpret_cast<const unsigned char*>(bytes.data()),
                                 bytes.size());
    yaml_document_t document{};
    yaml_value output;
    bool valid = false;
    if (yaml_parser_load(&parser, &document))
    {
        valid = decoder{document}.read(output, yaml_document_get_root_node(&document), 8);
        yaml_document_delete(&document);
        if (valid)
        {
            valid = yaml_parser_load(&parser, &document) != 0;
            if (valid)
            {
                valid = !yaml_document_get_root_node(&document);
                yaml_document_delete(&document);
            }
        }
    }

    yaml_parser_delete(&parser);
    if (!valid)
    {
        return std::nullopt;
    }

    return output;
}

/// @brief Use double quotes and escapes for control characters and YAML metacharacters.
std::string quote_yaml(std::string_view text)
{
    constexpr std::string_view digits = "0123456789ABCDEF";
    std::string output{"\""};
    for (char value : text)
    {
        const auto code = static_cast<unsigned char>(value);
        if (code < 32 || code == 127)
        {
            output += "\\x";
            output += digits[code >> 4];
            output += digits[code & 15];
            continue;
        }

        if (value == '"' || value == '\\')
        {
            output += '\\';
        }

        output += value;
    }

    output += '"';
    return output;
}
} // namespace atlas::application
