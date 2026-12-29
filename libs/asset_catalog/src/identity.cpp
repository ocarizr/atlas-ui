/** @file @brief Canonical persistent namespace, ordinal and type serialization. */
#include <algorithm>
#include <atlas/assets/catalog.hpp>
#include <limits>
#include <stdexcept>

namespace atlas::assets
{
namespace
{
constexpr std::string_view digits = "0123456789abcdef"; ///< Canonical lowercase hexadecimal digits.
constexpr auto types = std::to_array<std::string_view>(
    {"ui", "view_model", "flow", "script", "texture", "shader", "material", "video", "audio",
     "localization", "menu", "submenu", "popup", "widget", "palette", "font",
     "text_style"}); ///< Stable v1 vocabulary in enumeration order.

/// @brief Distinguish a valid ordinal from the two reserved sentinels.
bool valid_ordinal(std::uint64_t value) noexcept
{
    return value && value != std::numeric_limits<std::uint64_t>::max();
}

/// @brief Decode a prevalidated lowercase sequence of at most sixteen digits.
std::uint64_t decode(std::string_view text) noexcept
{
    std::uint64_t value = 0;
    for (const auto digit : text)
    {
        value = (value << 4) | digits.find(digit);
    }

    return value;
}

/// @brief Check the current allocation watermark against every owned ordinal.
bool covers_records(const catalog_document& draft) noexcept
{
    return draft.next_local &&
           std::ranges::none_of(draft.records,
                                [&](const auto& record)
                                {
                                    return record.reference.id.space != draft.space ||
                                           record.reference.id.local >= draft.next_local;
                                });
}

} // namespace

/// @brief Check width and spelling before indexing the input.
catalog_result<namespace_id> try_parse_namespace(std::string_view text)
{
    namespace_id id;
    if (text.size() != id.bytes.size() * 2 || text.find_first_not_of(digits) != text.npos)
    {
        return catalog_result<namespace_id>::failure(
            catalog_error{catalog_errc::invalid_identity,
                          "Asset namespace requires exactly 32 lowercase hex digits"});
    }

    for (std::size_t i = 0; i < id.bytes.size(); ++i)
    {
        id.bytes[i] = static_cast<std::uint8_t>(decode(text.substr(i * 2, 2)));
    }

    if (id == namespace_id{})
    {
        return catalog_result<namespace_id>::failure(
            catalog_error{catalog_errc::invalid_identity, "Asset namespace must be nonzero"});
    }

    return catalog_result<namespace_id>::success(id);
}

/// @brief Decode one exact fixed-width project namespace.
namespace_id parse_namespace(std::string_view text)
{
    auto value = try_parse_namespace(text);
    if (!value.has_value())
    {
        return {};
    }

    return *value.value_if();
}

/// @brief Encode bytes in canonical order without relying on host endianness.
catalog_result<std::string> try_format_namespace(namespace_id id)
{
    if (id == namespace_id{})
    {
        return catalog_result<std::string>::failure(
            catalog_error{catalog_errc::invalid_identity, "Asset namespace must be nonzero"});
    }

    std::string text;
    text.reserve(id.bytes.size() * 2);
    for (const auto byte : id.bytes)
    {
        text += digits[byte >> 4];
        text += digits[byte & 0xf];
    }

    return catalog_result<std::string>::success(std::move(text));
}

/// @brief Encode a namespace for direct-returning callers.
std::string format_namespace(namespace_id id)
{
    auto value = try_format_namespace(id);
    if (!value.has_value())
    {
        return {};
    }

    return std::move(*value.value_if());
}

/// @brief Decode the exact namespace and unsigned ordinal persisted by the catalog.
catalog_result<asset_id> try_parse_id(std::string_view text)
{
    if (text.size() != 49 || text[32] != ':' ||
        text.substr(33).find_first_not_of(digits) != text.npos)
    {
        return catalog_result<asset_id>::failure(
            catalog_error{catalog_errc::invalid_identity, "Invalid persistent asset ID shape"});
    }

    auto space = try_parse_namespace(text.substr(0, 32));
    if (auto* error = space.error_if())
    {
        return catalog_result<asset_id>::failure(std::move(*error));
    }

    const auto local = decode(text.substr(33));
    if (!valid_ordinal(local))
    {
        return catalog_result<asset_id>::failure(
            catalog_error{catalog_errc::invalid_identity, "Asset ordinal is reserved"});
    }

    return catalog_result<asset_id>::success(asset_id{*space.value_if(), local});
}

/// @brief Decode the namespace and unsigned ordinal for existing callers.
asset_id parse_id(std::string_view text)
{
    auto value = try_parse_id(text);
    if (!value.has_value())
    {
        return {};
    }

    return *value.value_if();
}

/// @brief Check the ordinal before encoding either field.
catalog_result<std::string> try_format_id(asset_id id)
{
    if (!valid_ordinal(id.local))
    {
        return catalog_result<std::string>::failure(
            catalog_error{catalog_errc::invalid_identity, "Asset ordinal is reserved"});
    }

    auto result = try_format_namespace(id.space);
    if (auto* text = result.value_if())
    {
        *text += ':';
        for (int shift = 60; shift >= 0; shift -= 4)
        {
            *text += digits[(id.local >> shift) & 0xf];
        }
    }

    return result;
}

/// @brief Encode the project and ordinal with leading zeroes and no revision or path.
std::string format_id(asset_id id)
{
    auto value = try_format_id(id);
    if (!value.has_value())
    {
        return {};
    }

    return std::move(*value.value_if());
}

/// @brief Keep the original ten wire tags stable while appending authored UI kinds.
bool is_ui(asset_type type) noexcept
{
    return type == asset_type::ui || type == asset_type::menu || type == asset_type::submenu ||
           type == asset_type::popup || type == asset_type::widget;
}

/// @brief Reject invalid enum values before serializing or compiling a catalog.
std::string_view format_type(asset_type type)
{
    const auto index = static_cast<std::size_t>(type);
    if (index >= types.size())
    {
        return {};
    }

    return types[index];
}

/// @brief Match only a known wire tag.
catalog_result<asset_type> try_parse_type(std::string_view name)
{
    const auto match = std::ranges::find(types, name);
    if (match == types.end())
    {
        return catalog_result<asset_type>::failure(
            catalog_error{catalog_errc::invalid_type, "Unknown asset type: " + std::string{name}});
    }

    return catalog_result<asset_type>::success(static_cast<asset_type>(match - types.begin()));
}

/// @brief Check bounds before indexing the wire vocabulary.
catalog_result<std::string_view> try_format_type(asset_type type)
{
    const auto index = static_cast<std::size_t>(type);
    if (index >= types.size())
    {
        return catalog_result<std::string_view>::failure(
            catalog_error{catalog_errc::invalid_type, "Unknown asset type value"});
    }

    return catalog_result<std::string_view>::success(types[index]);
}

/// @brief Advance the watermark only after checking every existing record.
catalog_result<asset_id> try_allocate_id(catalog_document& draft)
{
    if (draft.space == namespace_id{})
    {
        return catalog_result<asset_id>::failure(
            catalog_error{catalog_errc::invalid_identity, "Asset namespace must be nonzero"});
    }

    if (draft.next_local == std::numeric_limits<std::uint64_t>::max())
    {
        return catalog_result<asset_id>::failure(
            catalog_error{catalog_errc::exhausted, "Asset identity namespace exhausted"});
    }

    if (!covers_records(draft))
    {
        return catalog_result<asset_id>::failure(
            catalog_error{catalog_errc::invalid_metadata,
                          "Asset allocation watermark does not cover existing records"});
    }

    return catalog_result<asset_id>::success(asset_id{draft.space, draft.next_local++});
}

/// @brief Preserve the allocation watermark across deleted records and failed authoring attempts.
asset_id allocate_id(catalog_document& draft)
{
    auto value = try_allocate_id(draft);
    if (!value.has_value())
    {
        return {};
    }

    return *value.value_if();
}
} // namespace atlas::assets
