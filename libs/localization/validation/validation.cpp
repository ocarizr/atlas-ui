/** @file @brief Read-only catalog admission with a caller-owned fallback index. */
#include "fields.hpp"
#include <algorithm>

namespace atlas::localization
{
namespace
{
/// @brief Compare validated tags without allocating a canonical copy.
bool same_tag(std::string_view left, std::string_view right) noexcept
{
    return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(),
                                                     [](char a, char b) noexcept
                                                     {
                                                         return detail::fold(a) == detail::fold(b);
                                                     });
}

/// @brief Check metadata before trusting any requested workspace size.
result<std::size_t, catalog_error> find_schema(const definition& source) noexcept
{
    /// @brief The fallback table position or its rejection reason.
    using selection = result<std::size_t, catalog_error>;
    if (source.languages.empty() || source.languages.size() > 128)
    {
        return selection::failure(
            catalog_error{catalog_errc::language_count, catalog_operation::catalog});
    }

    const auto fallback = detail::check_tag(source.fallback, catalog_operation::fallback);
    if (const auto* error = fallback.error_if())
    {
        return selection::failure(*error);
    }

    auto selected = catalog_error::absent;
    for (std::size_t i = 0; i < source.languages.size(); ++i)
    {
        const auto& table = source.languages[i];
        const auto tag = detail::check_tag(table.tag, catalog_operation::language, i);
        if (const auto* error = tag.error_if())
        {
            return selection::failure(*error);
        }

        for (std::size_t j = 0; j < i; ++j)
        {
            if (same_tag(table.tag, source.languages[j].tag))
            {
                return selection::failure(catalog_error{catalog_errc::duplicate_language,
                                                        catalog_operation::language, i});
            }
        }

        if (table.messages.size() > 65536)
        {
            return selection::failure(
                catalog_error{catalog_errc::message_count, catalog_operation::language, i});
        }

        if (table.direction > text_direction::right_to_left)
        {
            return selection::failure(
                catalog_error{catalog_errc::invalid_direction, catalog_operation::language, i});
        }

        if (same_tag(table.tag, source.fallback))
        {
            selected = i;
        }
    }

    if (selected == catalog_error::absent)
    {
        return selection::failure(
            catalog_error{catalog_errc::missing_fallback, catalog_operation::fallback});
    }

    return selection::success(selected);
}

/// @brief Check every field before charging the bounded decoded byte total.
validation_result check_message(const message& value, std::size_t table, std::size_t index,
                                std::size_t& bytes) noexcept
{
    auto key = detail::check_text(value.key, 128, catalog_operation::key, table, index);
    if (!key.has_value())
    {
        return key;
    }

    if (value.key.empty())
    {
        return validation_result::failure(
            catalog_error{catalog_errc::empty_key, catalog_operation::key, table, index});
    }

    bool plural = false;
    for (std::size_t i = 0; i < value.forms.size(); ++i)
    {
        if (const auto& form = value.forms[i])
        {
            plural = true;
            auto checked =
                detail::check_text(*form, 16384, catalog_operation::form, table, index, i);
            if (!checked.has_value())
            {
                return checked;
            }

            bytes += form->size();
        }
    }

    if (value.text)
    {
        auto checked =
            detail::check_text(*value.text, 16384, catalog_operation::literal, table, index);
        if (!checked.has_value())
        {
            return checked;
        }

        bytes += value.text->size();
    }

    if (value.text.has_value() == plural || (plural && !value.forms[5]))
    {
        return validation_result::failure(
            catalog_error{catalog_errc::invalid_message, catalog_operation::message, table, index});
    }

    bytes += value.key.size();
    if (bytes > std::size_t{8} * 1024 * 1024)
    {
        return validation_result::failure(
            catalog_error{catalog_errc::decoded_limit, catalog_operation::message, table, index});
    }

    return validation_result::success();
}

/// @brief Sort only caller storage. Original positions break ties for deterministic duplicates.
validation_result index_schema(const language& schema, std::size_t table,
                               std::span<validation_slot> slots, std::size_t& bytes) noexcept
{
    const auto& messages = schema.messages;
    for (std::size_t i = 0; i < messages.size(); ++i)
    {
        auto checked = check_message(messages[i], table, i, bytes);
        if (!checked.has_value())
        {
            return checked;
        }

        slots[i] = {static_cast<std::uint16_t>(i), 0};
    }

    if (slots.size() > 1)
    {
        std::sort(slots.data(), slots.data() + slots.size(),
                  [&](validation_slot a, validation_slot b) noexcept
                  {
                      const auto order = messages[a.index].key.compare(messages[b.index].key);
                      return order < 0 || (order == 0 && a.index < b.index);
                  });
    }

    for (std::size_t i = 1; i < slots.size(); ++i)
    {
        const auto index = slots[i].index;
        if (messages[slots[i - 1].index].key == messages[index].key)
        {
            return validation_result::failure(catalog_error{
                catalog_errc::duplicate_key, catalog_operation::schema, table, index});
        }
    }

    return validation_result::success();
}

/// @brief Keep logarithmic probes even when checked STL algorithms verify sorted ranges.
validation_slot* lookup(std::span<validation_slot> slots, const language& schema,
                        const std::string& key) noexcept
{
    while (!slots.empty())
    {
        const auto mid = slots.size() / 2;
        const auto order = schema.messages[slots[mid].index].key.compare(key);
        if (order == 0)
        {
            return &slots[mid];
        }

        slots = order < 0 ? slots.subspan(mid + 1) : slots.first(mid);
    }

    return nullptr;
}
} // namespace

/// @brief Validate fallback first, then visit translations in authored order.
validation_result validate_catalog(const definition& source,
                                   std::span<validation_slot> scratch) noexcept
{
    const auto selection = find_schema(source);
    if (const auto* error = selection.error_if())
    {
        return validation_result::failure(*error);
    }

    const auto fallback = *selection.value_if();
    const auto& schema = source.languages[fallback];
    if (scratch.size() < schema.messages.size())
    {
        catalog_error error{catalog_errc::insufficient_space, catalog_operation::schema, fallback};
        error.required_slots = schema.messages.size();
        return validation_result::failure(error);
    }

    auto slots = scratch.first(schema.messages.size());
    std::size_t bytes = 0;
    auto indexed = index_schema(schema, fallback, slots, bytes);
    if (!indexed.has_value())
    {
        return indexed;
    }

    for (std::size_t i = 0; i < source.languages.size(); ++i)
    {
        if (i == fallback)
        {
            continue;
        }

        const auto& messages = source.languages[i].messages;
        for (std::size_t j = 0; j < messages.size(); ++j)
        {
            auto checked = check_message(messages[j], i, j, bytes);
            if (!checked.has_value())
            {
                return checked;
            }

            auto* slot = lookup(slots, schema, messages[j].key);
            if (!slot || slot->seen == i + 1)
            {
                const auto code = slot ? catalog_errc::duplicate_key : catalog_errc::unknown_key;
                return validation_result::failure(
                    catalog_error{code, catalog_operation::schema, i, j});
            }

            slot->seen = static_cast<std::uint8_t>(i + 1);
        }
    }

    return validation_result::success();
}
} // namespace atlas::localization
