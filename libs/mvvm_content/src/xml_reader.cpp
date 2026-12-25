/** @file @brief Deserialize editable definitions from bounded streamer-provided UTF-8 buffers. */
#include "content_state.hpp"

namespace atlas::mvvm_content::detail
{
/// @brief Bound each collection before appending owned authoring metadata.
bool xml_reader::room(std::size_t size, std::size_t maximum)
{
    if (!error && size >= maximum)
    {
        error =
            content_error{content_errc::collection_limit, "MVVM XML collection limit exhausted"};
    }

    return !error;
}

/// @brief Actions/events use the same signature grammar without sharing their namespace.
void xml_reader::read_signals(pugi::xml_node parent, const char* tag,
                              std::vector<mvvm::signal_definition>& result)
{
    attributes(parent, {});
    for (const auto node : children(parent))
    {
        if (std::string_view{node.name()} != tag)
        {
            reject(node, "unexpected MVVM signal element");
            return;
        }

        if (!room(result.size(), limits.schema.max_signals))
        {
            return;
        }

        attributes(node, {"name"});
        mvvm::signal_definition signal{required(node, "name")};
        for (const auto parameter : children(node))
        {
            if (std::string_view{parameter.name()} != "Param")
            {
                reject(parameter, "unexpected MVVM parameter element");
                return;
            }

            if (!room(signal.parameters.size(), limits.schema.max_parameters))
            {
                return;
            }

            attributes(parameter, {"name", "type"});
            empty(parameter);
            signal.parameters.push_back({required(parameter, "name"), parse_type(parameter)});
        }

        result.push_back(std::move(signal));
    }
}

/// @brief Each group can appear at most once under the ViewModel root.
void xml_reader::read_groups(pugi::xml_node root, mvvm::definition& result)
{
    bool fields = false, actions = false, events = false, collections = false;
    for (const auto group : children(root))
    {
        const std::string_view name = group.name();
        if (name == "Fields" && !fields)
        {
            fields = true;
            read_fields(group, result.fields);
        }
        else if (name == "Collections" && !collections)
        {
            collections = true;
            read_collections(group, result);
        }
        else if (name == "Actions" && !actions)
        {
            actions = true;
            read_signals(group, "Action", result.actions);
        }
        else if (name == "Events" && !events)
        {
            events = true;
            read_signals(group, "Event", result.events);
        }
        else
        {
            reject(group, "unknown or duplicate MVVM XML group");
        }

        if (error)
        {
            break;
        }
    }
}

/// @brief Borrow a complete document from caller storage and validate before publication.
parsed_definition xml_reader::read(std::string_view bytes)
{
    if (auto failure = check_limits(limits))
    {
        return parsed_definition::failure(*failure);
    }

    if (bytes.size() > limits.max_bytes)
    {
        return parsed_definition::failure(content_error{
            content_errc::input_limit, "MVVM text byte limit exhausted", limits.max_bytes});
    }

    if (const auto bad = mvvm::invalid_text_byte(bytes))
    {
        return parsed_definition::failure(
            content_error{content_errc::xml_syntax, "invalid MVVM UTF-8", *bad});
    }

    pugi::xml_document document;
    const auto parsed =
        document.load_buffer(bytes.data(), bytes.size(), pugi::parse_full, pugi::encoding_utf8);
    if (!parsed)
    {
        return parsed_definition::failure(content_error{content_errc::xml_syntax,
                                                        parsed.description(),
                                                        static_cast<std::size_t>(parsed.offset)});
    }

    pugi::xml_node root;
    for (const auto node : document.children())
    {
        if (node.type() == pugi::node_declaration || node.type() == pugi::node_comment)
        {
            continue;
        }

        if (node.type() != pugi::node_element || root)
        {
            reject(node, "MVVM XML requires one root without DTD/PI");
            return parsed_definition::failure(*error);
        }

        root = node;
    }

    if (!root || std::string_view{root.name()} != "ViewModel")
    {
        reject(root, "missing ViewModel XML root");
        return parsed_definition::failure(*error);
    }

    attributes(root, {"version", "name"});
    if (required(root, "version") != "1")
    {
        reject(root, "unsupported MVVM XML version");
        return parsed_definition::failure(*error);
    }

    mvvm::definition result{required(root, "name")};
    read_groups(root, result);
    if (error)
    {
        return parsed_definition::failure(*error);
    }

    if (auto failure = check_definition(result, limits))
    {
        return parsed_definition::failure(*failure);
    }

    return parsed_definition::success(std::move(result));
}
} // namespace atlas::mvvm_content::detail
