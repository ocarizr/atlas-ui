/** @file @brief Immutable captures validate schema, owner, key and insertion generation. */
#include "collection_state.hpp"

namespace atlas::mvvm
{
/// @brief Retain immutable storage independently of the model owner.
collection_view::collection_view(std::shared_ptr<const detail::collection_data> data)
    : data_(std::move(data))
{
}

/// @brief Observe the published order without accessing mutable model state.
std::size_t collection_view::size() const noexcept
{
    return data_ ? data_->rows.size() : 0;
}

/// @brief Empty snapshots retain the same checked collection layout identity as populated ones.
collection_handle collection_view::collection() const noexcept
{
    return data_ ? data_->slot : collection_handle{};
}

/// @brief Reject positions outside this captured version of the collection.
item_handle collection_view::item(std::size_t position) const
{
    return position < size() ? data_->rows[position] : item_handle{};
}

/// @brief Resolve a numeric stable key through the immutable sorted index.
item_handle collection_view::find(std::uint64_t key) const
{
    if (!data_)
    {
        return {};
    }

    const auto& index = data_->index;
    const auto it = std::lower_bound(index.begin(), index.end(), key,
                                     [](const auto& entry, auto target)
                                     {
                                         return entry.first < target;
                                     });
    if (it == index.end() || it->first != key)
    {
        return {};
    }

    return item(it->second);
}

/// @brief Validate full item generation and field layout before borrowing a value.
const value* collection_view::read(item_handle identity, item_field_handle field) const
{
    if (!data_ || !identity.generation || !data_->description.item_type(field) ||
        field.collection != data_->slot || identity.collection != data_->slot ||
        find(identity.key) != identity)
    {
        return nullptr;
    }

    const auto position = std::lower_bound(data_->index.begin(), data_->index.end(), identity.key,
                                           [](const auto& entry, auto key)
                                           {
                                               return entry.first < key;
                                           })
                              ->second;
    return &data_->values[position * data_->description.describe(data_->slot)->fields.size() +
                          field.index];
}

/// @brief Reject nonboolean fields through the closed scalar variant.
std::optional<bool> collection_view::boolean(item_handle identity, item_field_handle field) const
{
    const auto* item = std::get_if<bool>(read(identity, field));
    if (!item)
    {
        return std::nullopt;
    }

    return *item;
}

/// @brief Read a signed integer without copying the record.
std::optional<std::int64_t> collection_view::integer(item_handle identity,
                                                     item_field_handle field) const
{
    const auto* item = std::get_if<std::int64_t>(read(identity, field));
    if (!item)
    {
        return std::nullopt;
    }

    return *item;
}

/// @brief Read a finite double from a retained snapshot.
std::optional<double> collection_view::number(item_handle identity, item_field_handle field) const
{
    const auto* item = std::get_if<double>(read(identity, field));
    if (!item)
    {
        return std::nullopt;
    }

    return *item;
}

/// @brief Borrow immutable text for the lifetime of this capture.
std::optional<std::string_view> collection_view::text(item_handle identity,
                                                      item_field_handle field) const
{
    const auto* item = std::get_if<std::string>(read(identity, field));
    if (!item)
    {
        return std::nullopt;
    }

    return *item;
}
} // namespace atlas::mvvm
