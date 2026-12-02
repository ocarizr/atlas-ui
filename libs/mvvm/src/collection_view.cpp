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
    return data_->rows.size();
}

/// @brief Empty snapshots retain the same checked collection layout identity as populated ones.
collection_handle collection_view::collection() const noexcept
{
    return data_->slot;
}

/// @brief Reject positions outside this captured version of the collection.
item_handle collection_view::item(std::size_t position) const
{
    return data_->rows.at(position);
}

/// @brief Resolve a numeric stable key through the immutable sorted index.
item_handle collection_view::find(std::uint64_t key) const
{
    const auto& index = data_->index;
    const auto it = std::lower_bound(index.begin(), index.end(), key,
                                     [](const auto& entry, auto target)
                                     {
                                         return entry.first < target;
                                     });
    if (it == index.end() || it->first != key)
    {
        throw std::invalid_argument("unknown MVVM item key");
    }

    return item(it->second);
}

/// @brief Validate full item generation and field layout before borrowing a value.
const value& collection_view::read(item_handle identity, item_field_handle field) const
{
    if (field.collection != data_->slot || identity.collection != data_->slot ||
        find(identity.key) != identity)
    {
        throw std::invalid_argument("foreign or stale MVVM item identity/field");
    }

    (void)data_->description.item_type(field);
    const auto position = std::lower_bound(data_->index.begin(), data_->index.end(), identity.key,
                                           [](const auto& entry, auto key)
                                           {
                                               return entry.first < key;
                                           })
                              ->second;
    return data_
        ->values[position * data_->description.describe(data_->slot).fields.size() + field.index];
}

/// @brief Reject nonboolean fields through the closed scalar variant.
bool collection_view::boolean(item_handle identity, item_field_handle field) const
{
    return std::get<bool>(read(identity, field));
}

/// @brief Read a signed integer without copying the record.
std::int64_t collection_view::integer(item_handle identity, item_field_handle field) const
{
    return std::get<std::int64_t>(read(identity, field));
}

/// @brief Read a finite double from a retained snapshot.
double collection_view::number(item_handle identity, item_field_handle field) const
{
    return std::get<double>(read(identity, field));
}

/// @brief Borrow immutable text for the lifetime of this capture.
std::string_view collection_view::text(item_handle identity, item_field_handle field) const
{
    return std::get<std::string>(read(identity, field));
}
} // namespace atlas::mvvm
