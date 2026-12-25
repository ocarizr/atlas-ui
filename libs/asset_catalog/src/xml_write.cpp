/** @file @brief Deterministic XML serialization of a validated central asset catalog. */
#include "catalog_limits.hpp"
#include <algorithm>
#include <atlas/assets/catalog.hpp>
#include <pugixml.hpp>
#include <stdexcept>

namespace atlas::assets
{
namespace
{
/// @brief Refuse incomplete nodes or attributes if the XML allocator declined storage.
bool attribute(pugi::xml_node node, const char* name, std::string_view value)
{
    return node.append_attribute(name).set_value(value.data(), value.size());
}

/// @brief Serialize both pieces of a validated reference atomically in the candidate tree.
bool reference(pugi::xml_node node, asset_ref ref)
{
    const auto id = try_format_id(ref.id);
    const auto type = try_format_type(ref.type);
    return id.has_value() && type.has_value() && attribute(node, "id", *id.value_if()) &&
           attribute(node, "type", *type.value_if());
}

/// @brief Emit fields and canonicalized link arrays in fixed schema order.
bool write_record(pugi::xml_node root, const asset_record& record)
{
    auto node = root.append_child("asset");
    if (!(reference(node, record.reference) && attribute(node, "root", record.source.root) &&
          attribute(node, "path", record.source.path) &&
          attribute(node, "revision", std::to_string(record.revision)) &&
          attribute(node, "byte-size", std::to_string(record.byte_size)) &&
          attribute(node, "importer", record.importer) &&
          attribute(node, "importer-version", std::to_string(record.importer_version)) &&
          attribute(node, "settings-version", std::to_string(record.settings_version))))
    {
        return false;
    }

    if (!record.source_hash.empty() && !attribute(node, "source-hash", record.source_hash))
    {
        return false;
    }

    for (const auto& dependency : record.dependencies)
    {
        if (!reference(node.append_child("dependency"), dependency))
        {
            return false;
        }
    }

    for (const auto& product : record.products)
    {
        const auto derived = node.append_child("derived");
        if (!attribute(derived, "role", product.role) || !reference(derived, product.target))
        {
            return false;
        }
    }

    return true;
}

/// @brief Stop growing the candidate buffer as soon as the publication budget is exhausted.
class xml_buffer final : public pugi::xml_writer
{
  public:
    std::string text;       ///< Complete bytes only when the budget was respected.
    bool exhausted = false; ///< Sticky rejection after the first oversized write.

    /// @brief Each chunk must fit completely in the remaining output budget.
    void write(const void* data, std::size_t size) override
    {
        if (exhausted || size > detail::max_xml_bytes - text.size())
        {
            exhausted = true;
            return;
        }

        text.append(static_cast<const char*>(data), size);
    }
};
} // namespace

/// @brief Only publish complete v1 metadata after every XML write succeeded.
catalog_result<std::string> try_write_xml(const catalog& snapshot,
                                          const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"catalog.write_xml", "assets.cpu"}};
    pugi::xml_document document;
    const auto root = document.append_child("asset-catalog");
    const auto& source = snapshot.document();
    const auto space = try_format_namespace(source.space);
    if (!space.has_value() || !attribute(root, "version", "1") ||
        !attribute(root, "namespace", *space.value_if()) ||
        !attribute(root, "next-local", std::to_string(source.next_local)) ||
        !std::ranges::all_of(source.records,
                             [&](const auto& record)
                             {
                                 return write_record(root, record);
                             }))
    {
        scope.fail();
        return catalog_result<std::string>::failure(
            catalog_error{catalog_errc::serialization, "Asset catalog XML serialization failed"});
    }

    xml_buffer output;
    document.save(output, "  ", pugi::format_default, pugi::encoding_utf8);
    if (output.exhausted)
    {
        scope.fail();
        return catalog_result<std::string>::failure(
            catalog_error{catalog_errc::byte_limit, "Asset catalog XML exceeded its byte limit"});
    }

    return catalog_result<std::string>::success(std::move(output.text));
}

/// @brief Preserve failure categories in the direct-returning interface.
std::string write_xml(const catalog& snapshot, const diagnostics::services& sinks)
{
    auto output = try_write_xml(snapshot, sinks);
    if (auto* text = output.value_if())
    {
        return std::move(*text);
    }

    return {};
}

} // namespace atlas::assets
