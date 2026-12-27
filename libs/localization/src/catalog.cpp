/** @file @brief Checked canonicalization and immutable lookup preparation. */
#include "../validation/fields.hpp"
#include "state.hpp"
#include <algorithm>

namespace atlas::localization
{
namespace
{
/// @brief Input has already passed the bounded tag check.
void fold_tag(std::string& tag) noexcept
{
    std::transform(tag.begin(), tag.end(), tag.begin(), detail::fold);
}
} // namespace

namespace detail
{
/// @brief Only validated, bounded table metadata can request index storage.
validation_result canonicalize(definition& source, std::vector<validation_slot>& slots) noexcept
{
    const auto admission = validate_catalog(source, {});

    if (const auto* error = admission.error_if())
    {
        if (error->code != catalog_errc::insufficient_space)
        {
            return validation_result::failure(*error);
        }

        slots.resize(error->required_slots);
        auto checked = validate_catalog(source, slots);
        if (!checked.has_value())
        {
            return checked;
        }
    }

    fold_tag(source.fallback);
    for (auto& table : source.languages)
    {
        fold_tag(table.tag);
    }

    return validation_result::success();
}

/// @brief Build immutable lookup tables only after semantic validation.
prepared prepare(definition source) noexcept
{
    std::vector<validation_slot> slots;
    const auto checked = canonicalize(source, slots);
    if (const auto* error = checked.error_if())
    {
        return prepared::failure(*error);
    }

    const auto fallback = std::find_if(source.languages.begin(), source.languages.end(),
                                       [&](const language& table)
                                       {
                                           return table.tag == source.fallback;
                                       });
    auto indexed_catalog = std::make_shared<catalog>();
    indexed_catalog->keys.reserve(slots.size());
    for (const auto& slot : slots)
    {
        indexed_catalog->keys.push_back(fallback->messages[slot.index].key);
    }

    indexed_catalog->data = std::move(source);
    for (const auto& table : indexed_catalog->data.languages)
    {
        auto& indexed = indexed_catalog->entries.emplace_back(indexed_catalog->keys.size());
        for (const auto& entry : table.messages)
        {
            const auto found = std::lower_bound(indexed_catalog->keys.begin(),
                                                indexed_catalog->keys.end(), entry.key);
            indexed[static_cast<std::size_t>(found - indexed_catalog->keys.begin())] = &entry;
        }
    }

    return prepared::success(std::move(indexed_catalog));
}
} // namespace detail

/// @brief Validate before allocating the canonical tag.
catalog_result<std::string> normalize_tag(std::string_view tag) noexcept
{
    const auto checked = detail::check_tag(tag, catalog_operation::language);
    if (const auto* error = checked.error_if())
    {
        return catalog_result<std::string>::failure(*error);
    }

    std::string normalized{tag};
    fold_tag(normalized);
    return catalog_result<std::string>::success(std::move(normalized));
}
} // namespace atlas::localization
