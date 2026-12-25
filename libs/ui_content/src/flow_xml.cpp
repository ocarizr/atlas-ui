/** @file @brief Strict XML serialization for viewport Flow graphs. */
#include "flow_versions.hpp"
#include "storage.hpp"
#include "xml_fields.hpp"
#include <atlas/ui_content/flow.hpp>

namespace atlas::ui_content
{
namespace
{
constexpr std::size_t max_flow_bytes = std::size_t{512} * 1024; ///< Bounded Flow authoring input.

/// @brief Preserve the authored value type without numeric or Boolean coercion.
void scalar(detail::fields& fields, mvvm::value& value)
{
    auto tag = mvvm::type_of(value);
    if (fields.reading() && !fields.node().attribute("type"))
    {
        fields.reject();
        return;
    }

    fields.choice("type", tag, std::array{"boolean", "integer", "number", "text"});
    if (fields.reading())
    {
        switch (tag)
        {
            case mvvm::value_type::boolean:
                value = false;
                break;
            case mvvm::value_type::integer:
                value = std::int64_t{};
                break;
            case mvvm::value_type::number:
                value = double{};
                break;
            case mvvm::value_type::text:
                value = std::string{};
                break;
        }
    }

    std::visit(
        [&](auto& data)
        {
            fields.value("value", data, true);
        },
        value);
}

/// @brief Encode a root or a child region using stable IDs.
void region_fields(detail::fields& fields, flow_region& value)
{
    fields.value("id", value.id, true);
    fields.value("initial", value.initial, true);
    fields.optional("owner", value.owner, !value.owner.empty());
    fields.optional("host", value.host, !value.host.empty());
    fields.optional("remember", value.remember, value.remember);
}

/// @brief Decode typed, persistent UI identities without paths.
void screen_fields(detail::fields& fields, flow_screen& value)
{
    fields.value("id", value.id, true);
    fields.value("region", value.region, true);
    const auto type = assets::try_format_type(value.asset.type);
    if (!type.has_value())
    {
        fields.reject();
        return;
    }

    auto kind = std::string{*type.value_if()};
    fields.optional("asset-type", kind, value.asset.type != assets::asset_type::ui);
    if (fields.reading())
    {
        const auto decoded = assets::try_parse_type(kind);
        if (!decoded.has_value())
        {
            fields.reject();
            return;
        }

        value.asset.type = *decoded.value_if();
    }

    fields.reference("asset", value.asset, value.asset.type);
    const auto policy = [&](const char* name, std::optional<bool>& item)
    {
        if (fields.reading())
        {
            if (fields.node().attribute(name))
            {
                item = false;
                fields.value(name, *item);
            }
        }
        else if (item)
        {
            fields.value(name, *item);
        }
    };
    policy("modal", value.popup.modal);
    policy("dismiss-outside", value.popup.dismiss_outside);
    policy("dismiss-back", value.popup.dismiss_back);
    fields.optional("focus", value.focus, !value.focus.empty());
}

/// @brief Match values to named guard parameters.
void parameter_fields(detail::fields& fields, flow_parameter& value)
{
    fields.value("id", value.id, true);
    scalar(fields, value.value);
}

/// @brief Apply the same exact scalar vocabulary to a transition guard.
void guard_fields(detail::fields& fields, flow_guard& value)
{
    fields.value("parameter", value.parameter, true);
    scalar(fields, value.equals);
}

/// @brief Encode one transition and an optional single guard.
void edge_fields(detail::fields& fields, flow_transition& value)
{
    fields.value("id", value.id, true);
    fields.value("from", value.from, true);
    fields.optional("to", value.to, !value.to.empty());
    if (fields.reading() && !fields.node().attribute("operation"))
    {
        fields.reject();
        return;
    }

    fields.choice("operation", value.operation,
                  std::array{"push", "replace", "pop", "back", "overlay", "reload", "exit_menu",
                             "close_popup"});
    fields.optional("enabled", value.enabled, !value.enabled);
    fields.optional("control", value.control, !value.control.empty());
    fields.optional("action", value.action, value.action != 0);
    if (fields.reading())
    {
        for (const auto child : fields.node().children())
        {
            if (child.type() == pugi::node_comment)
            {
                continue;
            }

            if (child.type() != pugi::node_element || std::string_view{child.name()} != "guard" ||
                value.guard)
            {
                fields.reject();
                return;
            }

            detail::fields guard{child, true};
            guard_fields(guard, value.guard.emplace());
            if (!guard.finish() || !detail::expect_empty(child))
            {
                fields.reject();
                return;
            }
        }
    }
    else if (value.guard)
    {
        detail::fields guard{fields.node().append_child("guard"), false};
        guard_fields(guard, *value.guard);
        if (!guard.finish())
        {
            fields.reject();
        }
    }
}

/// @brief Bound each sequence before appending a new untrusted declaration.
template <class T, class Codec>
bool read_record(pugi::xml_node node, std::vector<T>& records, std::size_t limit, Codec codec)
{
    if (records.size() >= limit)
    {
        return false;
    }

    detail::fields fields{node, true};
    codec(fields, records.emplace_back());
    return fields.finish() && (std::is_same_v<T, flow_transition> || detail::expect_empty(node));
}

/// @brief Emit the canonical declaration order for each record kind.
template <class T, class Codec>
bool write_records(pugi::xml_node root, const char* name, const std::vector<T>& records,
                   Codec codec)
{
    for (const auto& source : records)
    {
        auto record = source;
        detail::fields fields{root.append_child(name), false};
        codec(fields, record);
        if (!fields.finish())
        {
            return false;
        }
    }

    return true;
}

/// @brief Own the canonical output without filesystem access.
struct writer : pugi::xml_writer
{
    bool valid = true;  ///< Set false when a chunk exceeds the output budget.
    std::string output; ///< Bounded output bytes.

    void write(const void* bytes, std::size_t size) override
    {
        if (!valid || size > max_flow_bytes - output.size())
        {
            valid = false;
            return;
        }

        output.append(static_cast<const char*>(bytes), size);
    } ///< Append a chunk from the XML writer.
};
} // namespace

/// @brief Parse a strict versioned document and publish only a validated graph.
std::optional<flow_document> parse_flow_xml(xml_source source)
{
    pugi::xml_document tree;
    const auto root = detail::read_root(tree, source.bytes, max_flow_bytes);
    if (!root)
    {
        return std::nullopt;
    }

    detail::fields fields{*root, true};
    std::string version;
    fields.value("version", version, true);
    if (!fields.finish() || std::string_view{root->name()} != "flow" ||
        (version != "1" && version != "2"))
    {
        return std::nullopt;
    }

    flow_document result;
    for (const auto node : root->children())
    {
        if (node.type() == pugi::node_comment)
        {
            continue;
        }

        if (node.type() != pugi::node_element)
        {
            return std::nullopt;
        }

        const std::string_view name = node.name();
        if (name == "region")
        {
            if (!read_record(node, result.regions, 64, region_fields))
            {
                return std::nullopt;
            }
        }
        else if (name == "screen")
        {
            if (!read_record(node, result.screens, 256, screen_fields))
            {
                return std::nullopt;
            }
        }
        else if (name == "parameter")
        {
            if (!read_record(node, result.parameters, 64, parameter_fields))
            {
                return std::nullopt;
            }
        }
        else if (name == "transition")
        {
            if (!read_record(node, result.transitions, 1024, edge_fields))
            {
                return std::nullopt;
            }
        }
        else
        {
            return std::nullopt;
        }
    }

    if (version == "1" && detail::flow_v2(result))
    {
        return std::nullopt;
    }

    if (!validate_flow(result))
    {
        return std::nullopt;
    }

    return result;
}

/// @brief Serialize validated graph data for authoring or source-control round trips.
std::string write_flow_xml(const flow_document& source)
{
    if (!validate_flow(source))
    {
        return {};
    }

    pugi::xml_document tree;
    auto root = tree.append_child("flow");
    root.append_attribute("version").set_value(detail::flow_v2(source) ? "2" : "1");
    if (!write_records(root, "region", source.regions, region_fields))
    {
        return {};
    }

    if (!write_records(root, "screen", source.screens, screen_fields))
    {
        return {};
    }

    if (!write_records(root, "parameter", source.parameters, parameter_fields))
    {
        return {};
    }

    if (!write_records(root, "transition", source.transitions, edge_fields))
    {
        return {};
    }

    writer result;
    tree.save(result, "  ");
    if (!result.valid)
    {
        return {};
    }

    return std::move(result.output);
}

/// @brief Load source graph data from the same typed catalog as its screens.
std::optional<flow_document> load_flow(assets::asset_ref source, const construction& options)
{
    if (source.type != assets::asset_type::flow)
    {
        return std::nullopt;
    }

    const auto description = options.storage.try_describe(source);
    const auto id = assets::try_format_id(source.id);
    if (!description.has_value() || !id.has_value())
    {
        return std::nullopt;
    }

    const auto bytes = detail::acquire(*description.value_if(), max_flow_bytes, options);
    if (!bytes)
    {
        return std::nullopt;
    }

    return parse_flow_xml({*bytes, *id.value_if()});
}
} // namespace atlas::ui_content
