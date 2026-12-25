/** @file @brief Canonical scalar spelling and bounded public authoring payloads. */
#include "content_state.hpp"
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace atlas::mvvm_content::detail
{
/// @brief Input limits prevent parser/codegen allocation from following unbounded content.
[[noreturn]] void reject_definition(const content_error& error)
{
    if (error.code == content_errc::limits)
    {
        throw std::invalid_argument("invalid MVVM content byte limit");
    }

    if (error.semantic)
    {
        error.semantic->raise();
    }
    else
    {
        throw std::overflow_error("MVVM content byte limit exhausted");
    }
}

/// @brief Stable XML type vocabulary is versioned independently of C++ variant layout.
std::string_view type_name(mvvm::value_type type)
{
    // Called only for a verified scalar variant or a checked signature parameter.
    static constexpr std::array<std::string_view, 4> names{"boolean", "integer", "number", "text"};
    return names[static_cast<std::size_t>(type)];
}

/// @brief Unknown types are errors, never strings by fallback.
mvvm::value_type xml_reader::parse_type(pugi::xml_node node)
{
    const auto name = required(node, "type");
    if (name == "boolean")
    {
        return mvvm::value_type::boolean;
    }

    if (name == "integer")
    {
        return mvvm::value_type::integer;
    }

    if (name == "number")
    {
        return mvvm::value_type::number;
    }

    if (name == "text")
    {
        return mvvm::value_type::text;
    }

    reject(node, "unknown MVVM XML type");
    return {};
}

/// @brief Parsing consumes the whole attribute and never depends on the current locale.
mvvm::value xml_reader::parse_value(pugi::xml_node node)
{
    const auto type = parse_type(node);
    auto text = required(node, "value");
    if (error)
    {
        return {};
    }

    if (type == mvvm::value_type::text)
    {
        return text;
    }

    if (type == mvvm::value_type::boolean)
    {
        if (text == "true")
        {
            return true;
        }

        if (text == "false")
        {
            return false;
        }

        reject(node, "invalid MVVM boolean");
        return {};
    }

    if (type == mvvm::value_type::integer)
    {
        std::int64_t result{};
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        {
            reject(node, "invalid MVVM integer");
            return {};
        }

        return result;
    }

    double result{};
    const auto parsed =
        std::from_chars(text.data(), text.data() + text.size(), result, std::chars_format::general);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
        !std::isfinite(result))
    {
        reject(node, "invalid MVVM number");
        return {};
    }

    return result;
}

/// @brief max_digits10 preserves every finite authored double through an XML round trip.
bool write_scalar(pugi::xml_node node, const mvvm::value& data)
{
    const auto type = type_name(mvvm::type_of(data));
    if (!node.append_attribute("type").set_value(type.data(), type.size()))
    {
        return false;
    }

    auto value = node.append_attribute("value");
    if (const auto* text = std::get_if<std::string>(&data))
    {
        return value.set_value(text->c_str());
    }

    if (const auto* boolean = std::get_if<bool>(&data))
    {
        return value.set_value(*boolean ? "true" : "false");
    }

    std::array<char, 128> buffer{};
    std::to_chars_result result;
    if (const auto* integer = std::get_if<std::int64_t>(&data))
    {
        result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), *integer);
    }
    else
    {
        // The validated variant has exactly four alternatives, three handled above.
        result =
            std::to_chars(buffer.data(), buffer.data() + buffer.size(), *std::get_if<double>(&data),
                          std::chars_format::general, std::numeric_limits<double>::max_digits10);
    }

    return result.ec == std::errc{} &&
           value.set_value(buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data()));
}

/// @brief Both scalar and item layouts require the same named typed fields.
bool write_fields(pugi::xml_node fields, const std::vector<mvvm::field_definition>& source)
{
    if (!fields)
    {
        return false;
    }

    for (const auto& field : source)
    {
        auto node = fields.append_child("Field");
        if (!node.append_attribute("name").set_value(field.name.c_str()) ||
            !write_scalar(node, field.initial))
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::mvvm_content::detail
