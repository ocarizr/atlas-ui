/**
 * @file
 * @brief Immutable keyed collection views and atomic edit vocabulary. */
#pragma once
#include <atlas/mvvm/schema.hpp>

namespace atlas::mvvm
{
/// @brief Instance-bound item identity; removal and reinsertion never reuse a generation.
struct item_handle
{
    std::uint64_t instance = 0;     ///< Unique mutable model owner.
    collection_handle collection{}; ///< Fixed item layout.
    std::uint64_t key = 0;          ///< Application key, independent of ordered position.
    std::uint64_t generation = 0;   ///< Nonreused insertion generation.
    bool operator==(const item_handle&) const = default; ///< Full identity.
};

namespace detail
{
struct collection_data; ///< Retained immutable snapshot storage.
}

/// @brief Copyable immutable capture; safe to publish to workers.
/// Last-release deallocation must obey the injected resource's threading contract.
class collection_view
{
  public:
    collection_view(const collection_view&) = default;            ///< Retain immutable storage.
    collection_view& operator=(const collection_view&) = default; ///< Retain immutable storage.

    bool valid() const noexcept
    {
        return static_cast<bool>(data_);
    } ///< An invalid capture has no collection identity.

    std::size_t size() const noexcept; ///< Ordered item count.
    collection_handle
    collection() const noexcept; ///< Exact layout identity, including empty captures.
    item_handle item(std::size_t position) const; ///< Checked ordered identity.
    item_handle find(std::uint64_t key) const;    ///< Checked key lookup, no string wiring.
    const value* read(item_handle item,
                      item_field_handle field) const; ///< Borrow while view lives.
    std::optional<bool> boolean(item_handle item,
                                item_field_handle field) const; ///< Checked logical read.
    std::optional<std::int64_t> integer(item_handle item,
                                        item_field_handle field) const; ///< Checked integer read.
    std::optional<double> number(item_handle item,
                                 item_field_handle field) const; ///< Checked finite number.
    std::optional<std::string_view> text(item_handle item,
                                         item_field_handle field) const; ///< Immutable text borrow.
  private:
    friend class view_model; ///< Captures are published only by the owning model.
    /// @brief Only a model may publish validated immutable collection storage.
    explicit collection_view(std::shared_ptr<const detail::collection_data> data);
    std::shared_ptr<const detail::collection_data> data_; ///< Owns schema, values and allocator.
};

/// @brief Ordered structural and typed item change events.
enum class collection_change_kind : std::uint8_t
{
    inserted,     ///< New generation at a validated position.
    removed,      ///< Retired generation; before snapshot retains its values.
    moved,        ///< Same generation at a different ordered position.
    replaced,     ///< Complete record replacement preserves key and generation.
    field_changed ///< One typed field changed; equal writes are suppressed.
};

/// @brief Transaction input; static constructors populate the relevant fields.
struct collection_edit
{
    collection_change_kind kind{}; ///< Operation discriminator.
    item_handle item{};            ///< Required live identity except for insertion.
    std::size_t position = 0;      ///< Insertion index or final move index.
    item_field_handle field{};     ///< Required for one-field changes.
    item_record record{};          ///< Inserted key/values, replacement values or one field value.
    static collection_edit insert(std::size_t position,
                                  item_record record); ///< Insert complete record.
    static collection_edit remove(item_handle item);   ///< Retire a live generation.
    static collection_edit move(item_handle item, std::size_t position); ///< Reorder a live item.
    static collection_edit replace(item_handle item,
                                   std::vector<value> fields); ///< Replace values.
    static collection_edit set(item_handle item, item_field_handle field,
                               value data); ///< Typed write.
};

/// @brief Positions refer to the working state immediately before/after each ordered edit.
struct collection_change
{
    collection_change_kind kind; ///< Structural or typed event.
    item_handle item;            ///< Affected stable identity.
    std::size_t before;          ///< Previous position; size_t max for insertion.
    std::size_t after;           ///< Resulting position; size_t max for removal.
    item_field_handle field{};   ///< Valid only for field_changed.
};

/// @brief One atomic publication; callbacks may retain either snapshot by copying it.
struct collection_notification
{
    collection_view before; ///< Immutable state before the transaction.
    collection_view after;  ///< Complete committed state visible before the first callback.

    /// @brief Bind change storage to the supplied allocator and retain both snapshots.
    collection_notification(const collection_view& previous, std::pmr::memory_resource* memory,
                            const collection_view& current)
        : before(previous), after(current), changes(0, memory)
    {
    }

    std::pmr::vector<collection_change> changes; ///< Deterministic edit order, no equal writes.
};
} // namespace atlas::mvvm
