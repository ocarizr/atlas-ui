/** @file @brief Strict v1 catalog XML parsing from already acquired bytes. */
#include "catalog_limits.hpp"
#include <algorithm>
#include <atlas/assets/catalog.hpp>
#include <charconv>
#include <initializer_list>
#include <optional>
#include <pugixml.hpp>
#include <stdexcept>

namespace atlas::assets
{
namespace
{
using rejection = std::optional<catalog_error>; ///< First invalid XML field.

/// @brief Require one instance of every field and reject undeclared attributes.
rejection attributes(pugi::xml_node node, std::initializer_list<const char*> required,
                     const char* optional = nullptr)
{
    std::size_t count = 0;
    for (auto attribute : node.attributes())
    {
        ++count;
        if (std::ranges::none_of(required,
                                 [&](std::string_view name)
                                 {
                                     return name == attribute.name();
                                 }) &&
            (!optional || std::string_view{optional} != attribute.name()))
        {
            return catalog_error{catalog_errc::invalid_xml,
                                 "Unknown catalog attribute: " + std::string{attribute.name()}};
        }
    }

    const std::size_t extra = optional && node.attribute(optional) ? 1 : 0;
    if (count != required.size() + static_cast<std::size_t>(extra))
    {
        return catalog_error{catalog_errc::invalid_xml,
                             "Missing or duplicate attributes on " + std::string{node.name()}};
    }

    for (const auto name : required)
    {
        if (!node.attribute(name))
        {
            return catalog_error{catalog_errc::invalid_xml,
                                 "Missing catalog attribute: " + std::string{name}};
        }
    }

    return {};
}

/// @brief Parse unsigned decimal values without truncation, defaults or partial consumption.
template <class Number> rejection number(pugi::xml_node node, const char* attribute, Number& value)
{
    const std::string_view text = node.attribute(attribute).value();
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
    {
        return catalog_error{catalog_errc::invalid_xml,
                             "Invalid catalog number: " + std::string{attribute}};
    }

    return {};
}

/// @brief Both record and reference elements persist the expected type explicitly.
rejection reference(pugi::xml_node node, asset_ref& target)
{
    auto id = try_parse_id(node.attribute("id").value());
    if (auto* error = id.error_if())
    {
        return std::move(*error);
    }

    auto type = try_parse_type(node.attribute("type").value());
    if (auto* error = type.error_if())
    {
        return std::move(*error);
    }

    target = {*id.value_if(), *type.value_if()};
    return {};
}

/// @brief Comments are ignored; all other child content must belong to the schema.
rejection read_links(pugi::xml_node node, asset_record& record)
{
    for (const auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element || child.first_child() ||
            record.dependencies.size() + record.products.size() >= detail::max_record_links)
        {
            return catalog_error{catalog_errc::invalid_xml,
                                 "Invalid catalog link content or link limit exceeded"};
        }

        const std::string_view kind = child.name();
        if (kind != "dependency" && kind != "derived")
        {
            return catalog_error{catalog_errc::invalid_xml,
                                 "Unknown catalog link: " + std::string{kind}};
        }

        if (auto error = kind == "dependency" ? attributes(child, {"id", "type"})
                                              : attributes(child, {"role", "id", "type"}))
        {
            return error;
        }

        asset_ref link;
        if (auto error = reference(child, link))
        {
            return error;
        }

        if (kind == "dependency")
        {
            record.dependencies.push_back(link);
        }
        else
        {
            record.products.push_back({child.attribute("role").value(), link});
        }
    }

    return {};
}

/// @brief Decode a complete record before adding it to the draft.
rejection read_record(pugi::xml_node node, asset_record& record)
{
    if (auto error = attributes(node,
                                {"id", "type", "root", "path", "revision", "byte-size", "importer",
                                 "importer-version", "settings-version"},
                                "source-hash"))
    {
        return error;
    }

    if (auto error = reference(node, record.reference))
    {
        return error;
    }

    record.source = {node.attribute("root").value(), node.attribute("path").value()};
    record.importer = node.attribute("importer").value();
    record.source_hash = node.attribute("source-hash").value();
    if (auto error = number(node, "revision", record.revision))
    {
        return error;
    }

    if (auto error = number(node, "byte-size", record.byte_size))
    {
        return error;
    }

    if (auto error = number(node, "importer-version", record.importer_version))
    {
        return error;
    }

    if (auto error = number(node, "settings-version", record.settings_version))
    {
        return error;
    }

    return read_links(node, record);
}

/// @brief Only a single catalog element and optional declaration/comments are permitted.
rejection catalog_root(const pugi::xml_document& document, pugi::xml_node& root)
{
    for (const auto node : document.children())
    {
        if (node.type() == pugi::node_comment || node.type() == pugi::node_declaration)
        {
            continue;
        }

        if (root || node.type() != pugi::node_element ||
            std::string_view{node.name()} != "asset-catalog")
        {
            return catalog_error{catalog_errc::invalid_xml,
                                 "Expected a single asset-catalog element without a DTD"};
        }

        root = node;
    }

    if (!root)
    {
        return catalog_error{catalog_errc::invalid_xml, "Missing asset-catalog element"};
    }

    return {};
}

/// @brief Decode only the supported version and bound record/link counts while reading.
rejection read_document(pugi::xml_node root, catalog_document& draft)
{
    if (auto error = attributes(root, {"version", "namespace", "next-local"}))
    {
        return error;
    }

    if (std::string_view{root.attribute("version").value()} != "1")
    {
        return catalog_error{catalog_errc::invalid_xml, "Unsupported asset catalog version"};
    }

    auto space = try_parse_namespace(root.attribute("namespace").value());
    if (auto* error = space.error_if())
    {
        return std::move(*error);
    }

    draft.space = *space.value_if();
    if (auto error = number(root, "next-local", draft.next_local))
    {
        return error;
    }

    std::size_t links = 0;
    for (const auto node : root.children())
    {
        if (node.type() == pugi::node_comment)
        {
            continue;
        }

        if (node.type() != pugi::node_element || std::string_view{node.name()} != "asset" ||
            draft.records.size() == detail::max_records)
        {
            return catalog_error{catalog_errc::invalid_xml,
                                 "Unexpected catalog element or record limit exceeded"};
        }

        asset_record record;
        if (auto error = read_record(node, record))
        {
            error->message =
                "asset at byte " + std::to_string(node.offset_debug()) + ": " + error->message;
            return error;
        }

        links += record.dependencies.size() + record.products.size();
        if (links > detail::max_catalog_links)
        {
            return catalog_error{catalog_errc::invalid_xml, "Asset catalog link limit exceeded"};
        }

        draft.records.push_back(std::move(record));
    }

    return {};
}

/// @brief Parse untrusted input before committing any record to the public snapshot.
rejection parse(std::string_view bytes, catalog_document& draft)
{
    if (bytes.size() > detail::max_xml_bytes)
    {
        return catalog_error{catalog_errc::byte_limit, "Asset catalog XML exceeded its byte limit"};
    }

    if (bytes.empty() || bytes.find('\0') != bytes.npos)
    {
        return catalog_error{catalog_errc::invalid_xml, "Invalid asset catalog XML byte payload"};
    }

    pugi::xml_document document;
    const auto parsed = document.load_buffer(
        bytes.data(), bytes.size(),
        (pugi::parse_full | pugi::parse_fragment) & ~pugi::parse_escapes, pugi::encoding_utf8);
    if (!parsed)
    {
        return catalog_error{catalog_errc::invalid_xml, "XML byte " +
                                                            std::to_string(parsed.offset) + ": " +
                                                            parsed.description()};
    }

    pugi::xml_node root;
    if (auto error = catalog_root(document, root))
    {
        return error;
    }

    return read_document(root, draft);
}

/// @brief Associate syntax and validation failures with their owning source.
catalog_result<catalog> read(std::string_view bytes, const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"catalog.read_xml", "assets.cpu"}};
    catalog_document draft;
    if (auto error = parse(bytes, draft))
    {
        scope.fail();
        return catalog_result<catalog>::failure(std::move(*error));
    }

    auto snapshot = try_compile(std::move(draft), sinks);
    if (!snapshot.has_value())
    {
        scope.fail();
    }

    return snapshot;
}

} // namespace

/// @brief Attach the source name even if the failure occurred during compilation.
catalog_result<catalog> try_read_xml(xml_source source, const diagnostics::services& sinks)
{
    auto snapshot = read(source.bytes, sinks);
    if (auto* error = snapshot.error_if())
    {
        error->message = std::string{source.name} + ": " + error->message;
    }

    return snapshot;
}
} // namespace atlas::assets
