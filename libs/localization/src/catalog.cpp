/** @file @brief Legacy exceptions, canonicalization and immutable lookup preparation. */
#include "../validation/fields.hpp"
#include "state.hpp"
#include <algorithm>
#include <stdexcept>

namespace atlas::localization
{
namespace
{
/// @brief Preserve legacy diagnostics at the throwing API boundary only.
void require_valid_fields(catalog_errc code)
{
    switch (code)
    {
        case catalog_errc::tag_length:
        {
            throw std::invalid_argument("invalid localization language tag");
        }
        case catalog_errc::invalid_subtag:
        {
            throw std::invalid_argument("invalid language subtag");
        }
        case catalog_errc::empty_subtag:
        {
            throw std::invalid_argument("empty language subtag");
        }
        case catalog_errc::text_limit:
        {
            throw std::invalid_argument("localization text budget exceeded");
        }
        case catalog_errc::invalid_utf8:
        {
            throw std::invalid_argument("invalid localization UTF-8");
        }
        case catalog_errc::truncated_utf8:
        {
            throw std::invalid_argument("truncated localization UTF-8");
        }
        case catalog_errc::invalid_continuation:
        {
            throw std::invalid_argument("invalid UTF-8 continuation");
        }
        case catalog_errc::invalid_scalar:
        {
            throw std::invalid_argument("invalid UTF-8 scalar");
        }
        case catalog_errc::empty_key:
        {
            throw std::invalid_argument("empty localization key");
        }
        case catalog_errc::invalid_message:
        {
            throw std::invalid_argument("message requires literal or plural with other");
        }
        case catalog_errc::decoded_limit:
        {
            throw std::invalid_argument("localization decoded byte budget exceeded");
        }
        default:
            return;
    }
}

/// @brief Check field diagnostics before catalog-wide rejection reasons.
void require_valid(const validation_result& checked)
{
    const auto* error = checked.error_if();
    if (!error)
    {
        return;
    }

    require_valid_fields(error->code);
    if (error->code == catalog_errc::language_count)
    {
        throw std::invalid_argument("localization language budget exceeded");
    }

    if (error->code == catalog_errc::duplicate_language ||
        error->code == catalog_errc::message_count ||
        error->code == catalog_errc::invalid_direction ||
        error->code == catalog_errc::insufficient_space)
    {
        throw std::invalid_argument("duplicate language or invalid table");
    }

    if (error->code == catalog_errc::duplicate_key)
    {
        throw std::invalid_argument("duplicate localization key");
    }

    if (error->code == catalog_errc::missing_fallback)
    {
        throw std::invalid_argument("fallback language is missing");
    }

    // Only an unknown translation remains. Future codes must also fail closed.
    throw std::invalid_argument("translation key absent from fallback schema");
}

/// @brief Input has already passed the bounded tag check.
void canonicalize(std::string& tag)
{
    std::transform(tag.begin(), tag.end(), tag.begin(), detail::fold);
}
} // namespace

namespace detail
{
/// @brief Only validated, bounded table metadata can request index storage.
std::shared_ptr<const catalog> prepare(definition source)
{
    const auto admission = validate_catalog(source, {});
    std::vector<validation_slot> slots;
    if (const auto* error = admission.error_if())
    {
        if (error->code != catalog_errc::insufficient_space)
        {
            require_valid(admission);
        }

        slots.resize(error->required_slots);
        require_valid(validate_catalog(source, slots));
    }

    canonicalize(source.fallback);
    for (auto& table : source.languages)
    {
        canonicalize(table.tag);
    }

    const auto fallback = std::find_if(source.languages.begin(), source.languages.end(),
                                       [&](const language& table)
                                       {
                                           return table.tag == source.fallback;
                                       });
    auto prepared = std::make_shared<catalog>();
    prepared->keys.reserve(slots.size());
    for (const auto& slot : slots)
    {
        prepared->keys.push_back(fallback->messages[slot.index].key);
    }

    prepared->data = std::move(source);
    for (const auto& table : prepared->data.languages)
    {
        auto& indexed = prepared->entries.emplace_back(prepared->keys.size());
        for (const auto& entry : table.messages)
        {
            const auto found =
                std::lower_bound(prepared->keys.begin(), prepared->keys.end(), entry.key);
            indexed[static_cast<std::size_t>(found - prepared->keys.begin())] = &entry;
        }
    }

    return prepared;
}

/// @brief Preserve the XML adapter's throwing UTF-8 check.
void validate_text(std::string_view value, std::size_t limit)
{
    require_valid(check_text(value, limit, catalog_operation::catalog));
}

} // namespace detail

/// @brief Validate before allocating the canonical tag.
std::string normalize_tag(std::string_view tag)
{
    require_valid(detail::check_tag(tag, catalog_operation::language));
    std::string normalized{tag};
    canonicalize(normalized);
    return normalized;
}

} // namespace atlas::localization
