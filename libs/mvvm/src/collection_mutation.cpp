/** @file @brief Checked edits apply only to private unpublished collection candidates. */
#include "collection_state.hpp"
#include "schema_state.hpp"
#include <limits>

namespace atlas::mvvm::detail
{

/// @brief Validate a complete record before copying it into a candidate snapshot.
void validate_record(const collection_definition& layout, std::span<const value> fields,
                     std::size_t max_text)
{
    if (fields.size() != layout.fields.size())
    {
        throw std::invalid_argument("MVVM item field count mismatch");
    }

    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        if (type_of(fields[i]) != type_of(layout.fields[i].initial))
        {
            throw std::invalid_argument("MVVM item field type mismatch");
        }

        detail::validate_value(fields[i], max_text);
    }
}

/// @brief Mutable candidate lookup never accepts a retired or foreign insertion generation.
std::size_t locate(const detail::collection_data& data, item_handle item)
{
    const auto it = std::find_if(data.rows.begin(), data.rows.end(),
                                 [&](const auto& row)
                                 {
                                     return row == item;
                                 });
    if (it == data.rows.end())
    {
        throw std::invalid_argument("foreign or stale MVVM item identity");
    }

    return static_cast<std::size_t>(it - data.rows.begin());
}

/// @brief Validate insertion identity, payload and size before extending a candidate.
void insert(detail::collection_data& data, const collection_edit& edit, std::uint64_t instance,
            std::uint64_t& sequence, std::pmr::vector<collection_change>& changes,
            const schema_limits& limits)
{
    auto& rows = data.rows;
    const auto& layout = data.description.describe(data.slot);
    const auto absent = std::numeric_limits<std::size_t>::max();
    if (rows.size() == limits.max_collection_items ||
        (!layout.fields.empty() &&
         rows.size() >= limits.max_collection_values / layout.fields.size()))
    {
        throw std::overflow_error("MVVM collection item/value limit exhausted");
    }

    if (!edit.record.key || edit.position > rows.size() ||
        std::ranges::any_of(rows,
                            [&](const auto& row)
                            {
                                return row.key == edit.record.key;
                            }))
    {
        throw std::invalid_argument("invalid or duplicate MVVM insertion key/position");
    }

    validate_record(layout, edit.record.fields, limits.max_text_bytes);
    if (sequence == std::numeric_limits<std::uint64_t>::max())
    {
        throw std::overflow_error("MVVM item generations exhausted");
    }

    const item_handle identity{instance, data.slot, edit.record.key, ++sequence};
    rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(edit.position), identity);
    data.values.insert(data.values.begin() +
                           static_cast<std::ptrdiff_t>(edit.position * layout.fields.size()),
                       edit.record.fields.begin(), edit.record.fields.end());
    changes.push_back({edit.kind, identity, absent, edit.position});
}

/// @brief Candidate edits never mutate published captures or previously admitted work.
void apply_collection_edit(detail::collection_data& data, const collection_edit& edit,
                           std::uint64_t instance, std::uint64_t& sequence,
                           std::pmr::vector<collection_change>& changes,
                           const schema_limits& limits)
{
    auto& rows = data.rows;
    const auto& layout = data.description.describe(data.slot);
    const auto absent = std::numeric_limits<std::size_t>::max();
    if (edit.kind == collection_change_kind::inserted)
    {
        insert(data, edit, instance, sequence, changes, limits);
        return;
    }

    const auto position = locate(data, edit.item);
    const auto width = layout.fields.size();
    auto first = data.values.begin() + static_cast<std::ptrdiff_t>(position * width);
    auto last = first + static_cast<std::ptrdiff_t>(width);
    switch (edit.kind)
    {
        case collection_change_kind::removed:
            rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(position));
            data.values.erase(first, last);
            changes.push_back({edit.kind, edit.item, position, absent});
            break;
        case collection_change_kind::moved:
        {
            if (edit.position >= rows.size())
            {
                throw std::invalid_argument("invalid MVVM move position");
            }

            if (edit.position == position)
            {
                break;
            }

            const auto from = static_cast<std::ptrdiff_t>(position);
            const auto to = static_cast<std::ptrdiff_t>(edit.position);
            if (from < to)
            {
                std::rotate(rows.begin() + from, rows.begin() + from + 1, rows.begin() + to + 1);
                std::rotate(first, last,
                            data.values.begin() +
                                static_cast<std::ptrdiff_t>((edit.position + 1) * width));
            }
            else
            {
                std::rotate(rows.begin() + to, rows.begin() + from, rows.begin() + from + 1);
                std::rotate(data.values.begin() +
                                static_cast<std::ptrdiff_t>(edit.position * width),
                            first, last);
            }

            changes.push_back({edit.kind, edit.item, position, edit.position});
            break;
        }
        case collection_change_kind::replaced:
            validate_record(layout, edit.record.fields, limits.max_text_bytes);
            if (!std::equal(first, last, edit.record.fields.begin()))
            {
                std::copy(edit.record.fields.begin(), edit.record.fields.end(), first);
                changes.push_back({edit.kind, edit.item, position, position});
            }
            break;
        case collection_change_kind::field_changed:
            if (edit.field.collection != data.slot || edit.record.fields.size() != 1 ||
                data.description.item_type(edit.field) != type_of(edit.record.fields.front()))
            {
                throw std::invalid_argument("MVVM item field type/identity mismatch");
            }
            detail::validate_value(edit.record.fields.front(), limits.max_text_bytes);
            if (data.values[position * width + edit.field.index] != edit.record.fields.front())
            {
                data.values[position * width + edit.field.index] = edit.record.fields.front();
                changes.push_back({edit.kind, edit.item, position, position, edit.field});
            }
            break;
        default:
            throw std::invalid_argument("invalid MVVM collection edit kind");
    }
}
} // namespace atlas::mvvm::detail
