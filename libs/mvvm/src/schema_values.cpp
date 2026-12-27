/** @file @brief Validate schema names and scalar or collection defaults without unwinding. */
#include "schema_state.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace atlas::mvvm::detail
{
/// @brief Cold-path identity generation must never wrap to a stale live handle.
std::optional<std::uint64_t> try_next_identity() noexcept
{
    static std::atomic<std::uint64_t> next{1};
    auto current = next.load();
    do
    {
        if (current == std::numeric_limits<std::uint64_t>::max())
        {
            return std::nullopt;
        }
    } while (!next.compare_exchange_weak(current, current + 1));

    return current;
}

/// @brief Identifiers are stable across XML, generated C++ and future editor references.
rejection check_name(std::string_view name) noexcept
{
    const auto letter = [](unsigned char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    };
    if (name.empty() || name.size() > 128 || !letter(static_cast<unsigned char>(name.front())))
    {
        return schema_error{schema_errc::name_length, "MVVM name requires 1..128 identifier bytes"};
    }

    for (const unsigned char c : name)
    {
        if (!letter(c) && !(c >= '0' && c <= '9') && c != '.' && c != '-')
        {
            return schema_error{schema_errc::identifier, "invalid MVVM identifier"};
        }
    }

    return std::nullopt;
}

/// @brief Boundary values never carry nonfinite doubles or unbounded malformed text.
rejection check_value(const value& data, std::size_t max_text) noexcept
{
    if (data.valueless_by_exception())
    {
        return schema_error{schema_errc::invalid_value, "invalid MVVM value"};
    }

    if (const auto* number = std::get_if<double>(&data); number && !std::isfinite(*number))
    {
        return schema_error{schema_errc::nonfinite, "MVVM numbers must be finite"};
    }

    if (const auto* text = std::get_if<std::string>(&data))
    {
        if (text->size() > max_text)
        {
            return schema_error{schema_errc::text_limit, "MVVM text limit exhausted"};
        }

        if (invalid_text_byte(*text))
        {
            return schema_error{schema_errc::invalid_text, "invalid MVVM UTF-8"};
        }
    }

    return std::nullopt;
}

/// @brief All records match the declared types and use nonzero unique keys.
rejection check_collection(const collection_definition& source, schema_limits limits)
{
    if (source.items.size() > limits.max_collection_items ||
        (!source.fields.empty() &&
         source.items.size() > limits.max_collection_values / source.fields.size()))
    {
        return schema_error{schema_errc::item_limit, "MVVM collection item/value limit exhausted"};
    }

    for (const auto& field : source.fields)
    {
        if (const auto error = check_value(field.initial, limits.max_text_bytes))
        {
            return error;
        }
    }

    std::vector<std::uint64_t> keys;
    keys.reserve(source.items.size());
    for (const auto& item : source.items)
    {
        if (!item.key || item.fields.size() != source.fields.size())
        {
            return schema_error{schema_errc::item_shape, "invalid MVVM item key or field count"};
        }

        keys.push_back(item.key);
        for (std::size_t i = 0; i < item.fields.size(); ++i)
        {
            if (type_of(item.fields[i]) != type_of(source.fields[i].initial))
            {
                return schema_error{schema_errc::item_type, "MVVM item field type mismatch"};
            }

            if (const auto error = check_value(item.fields[i], limits.max_text_bytes))
            {
                return error;
            }
        }
    }

    std::sort(keys.begin(), keys.end());
    if (std::adjacent_find(keys.begin(), keys.end()) != keys.end())
    {
        return schema_error{schema_errc::duplicate_key, "duplicate MVVM item key"};
    }

    return std::nullopt;
}

} // namespace atlas::mvvm::detail
