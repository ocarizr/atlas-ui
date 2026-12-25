/** @file @brief Strict byte-only XML string-table loading with bounded decoded state. */
#include "../validation/fields.hpp"
#include "state.hpp"
#include <algorithm>
#include <pugixml.hpp>
#include <set>

namespace atlas::localization
{
namespace
{
/// @brief Canonical XML tokens in cardinal category order.
constexpr std::array category_names{"zero", "one", "two", "few", "many", "other"};

/// @brief Reject unrecognized attributes instead of silently losing authored metadata.
bool attributes(pugi::xml_node node, std::initializer_list<std::string_view> allowed)
{
    std::set<std::string_view> seen;
    for (auto value : node.attributes())
    {
        if (!seen.insert(value.name()).second ||
            std::find(allowed.begin(), allowed.end(), value.name()) == allowed.end())
        {
            return false;
        }
    }

    return true;
}

/// @brief Literal values contain text/CDATA only, never nested markup.
std::optional<std::string> literal(pugi::xml_node node)
{
    std::string result;
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_pcdata && child.type() != pugi::node_cdata)
        {
            return std::nullopt;
        }

        result += child.value();
    }

    return result;
}

/// @brief Parse a bounded message with no implicit fallback plural policy.
std::optional<message> read_message(pugi::xml_node node)
{
    if (!attributes(node, {"key"}))
    {
        return std::nullopt;
    }

    message result;
    result.key = node.attribute("key").value();
    const std::string_view kind = node.name();
    if (kind == "string")
    {
        result.text = literal(node);
        if (!result.text)
        {
            return std::nullopt;
        }

        return result;
    }

    if (kind != "plural")
    {
        return std::nullopt;
    }

    for (auto form : node.children())
    {
        if (form.type() == pugi::node_comment)
        {
            continue;
        }

        if (form.type() != pugi::node_element || std::string_view{form.name()} != "form" ||
            !attributes(form, {"category"}))
        {
            return std::nullopt;
        }

        const std::string_view name = form.attribute("category").value();
        const auto category = std::ranges::find(category_names, name);
        if (category == category_names.end())
        {
            return std::nullopt;
        }

        auto& field = result.forms[static_cast<std::size_t>(category - category_names.begin())];
        if (field)
        {
            return std::nullopt;
        }

        field = literal(form);
        if (!field)
        {
            return std::nullopt;
        }
    }

    return result;
}

constexpr auto xml_limit = std::size_t{8} * 1024 * 1024; ///< Maximum encoded bytes.

/// @brief Report the offending node when pugixml retained its byte offset.
catalog_error malformed(pugi::xml_node node)
{
    const auto offset = node.offset_debug();
    catalog_error error{catalog_errc::xml_structure, catalog_operation::parse};
    if (offset >= 0)
    {
        error.byte_offset = static_cast<std::size_t>(offset);
    }

    return error;
}

/// @brief Admit a complete language table before moving it into the document.
catalog_result<language> read_language(pugi::xml_node node)
{
    /// @brief One parsed table or a source diagnostic.
    using parsed = catalog_result<language>;
    if (std::string_view{node.name()} != "language" || !attributes(node, {"tag", "direction"}))
    {
        return parsed::failure(malformed(node));
    }

    language table;
    table.tag = node.attribute("tag").value();
    const std::string_view direction = node.attribute("direction").value();
    if (direction == "rtl")
    {
        table.direction = text_direction::right_to_left;
    }
    else if (direction != "ltr")
    {
        return parsed::failure(malformed(node));
    }

    for (auto entry : node.children())
    {
        if (entry.type() == pugi::node_comment)
        {
            continue;
        }

        if (table.messages.size() >= 65536)
        {
            return parsed::failure(
                catalog_error{catalog_errc::message_count, catalog_operation::parse});
        }

        auto value = read_message(entry);
        if (!value)
        {
            return parsed::failure(malformed(entry));
        }

        table.messages.push_back(std::move(*value));
    }

    return parsed::success(std::move(table));
}
} // namespace

/// @brief Reject malformed UTF-8 and doctypes before constructing an immutable schema.
catalog_result<definition> parse_xml(std::string_view bytes,
                                     const diagnostics::services& sinks) noexcept
{
    diagnostics::operation_measurement scope{sinks, {"localization.parse", "localization.cpu"}};
    const auto fail = [&](catalog_error error)
    {
        scope.fail();
        return catalog_result<definition>::failure(error);
    };
    const auto utf8 = detail::check_text(bytes, xml_limit, catalog_operation::parse);
    if (const auto* error = utf8.error_if())
    {
        return fail(*error);
    }

    if (bytes.find("<!DOCTYPE") != bytes.npos)
    {
        return fail({catalog_errc::xml_structure, catalog_operation::parse});
    }

    pugi::xml_document xml;
    const auto parsed =
        xml.load_buffer(bytes.data(), bytes.size(),
                        pugi::parse_default | pugi::parse_comments | pugi::parse_ws_pcdata_single,
                        pugi::encoding_utf8);
    if (!parsed)
    {
        catalog_error error{catalog_errc::xml_syntax, catalog_operation::parse};
        error.byte_offset = static_cast<std::size_t>(parsed.offset);
        return fail(error);
    }

    const auto root = xml.document_element();
    if (std::string_view{root.name()} != "localization" || !attributes(root, {"fallback"}))
    {
        return fail(malformed(root));
    }

    for (const auto node : xml.children())
    {
        if (node.type() == pugi::node_element && node != root)
        {
            return fail(malformed(node));
        }
    }

    definition result;
    result.fallback = root.attribute("fallback").value();
    for (const auto node : root.children())
    {
        if (node.type() == pugi::node_comment)
        {
            continue;
        }

        if (result.languages.size() >= 128)
        {
            return fail({catalog_errc::language_count, catalog_operation::parse});
        }

        auto value = read_language(node);
        if (const auto* error = value.error_if())
        {
            return fail(*error);
        }

        result.languages.push_back(std::move(*value.value_if()));
    }

    std::vector<validation_slot> scratch;
    const auto checked = detail::canonicalize(result, scratch);
    if (const auto* error = checked.error_if())
    {
        return fail(*error);
    }

    return catalog_result<definition>::success(std::move(result));
}
} // namespace atlas::localization
