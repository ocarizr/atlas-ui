/** @file @brief Bounded transactional collection admission and owner publication. */
#include "runtime_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::mvvm
{
/// @brief Construct independent initial generations and allocator-retaining snapshots.
bool view_model::impl::initialize_collections()
{
    collections.reserve(layout->source.collections.size());
    for (std::size_t i = 0; i < layout->source.collections.size(); ++i)
    {
        const collection_handle slot{description.identity(), static_cast<std::uint32_t>(i)};
        auto data = std::make_shared<detail::collection_data>(memory, description, slot);
        const auto& definition = *description.describe(slot);
        const auto count = definition.items.size();
        if (!reserve_bytes(count * sizeof(item_handle)) ||
            !reserve_bytes(count * definition.fields.size() * sizeof(value)) ||
            !reserve_bytes(count * sizeof(std::pair<std::uint64_t, std::size_t>)))
        {
            return false;
        }

        data->rows.reserve(count);
        data->values.reserve(count * definition.fields.size());
        for (const auto& item : definition.items)
        {
            data->rows.push_back({instance, slot, item.key, ++item_sequence});
            data->values.insert(data->values.end(), item.fields.begin(), item.fields.end());
        }

        data->reindex();
        collections.push_back(std::move(data));
    }

    return true;
}

/// @brief Capture only committed state on the owner; the result may travel to workers.
collection_view view_model::capture(collection_handle slot) const
{
    if (!impl_->owner() || !impl_->description.describe(slot))
    {
        return collection_view{nullptr};
    }

    return collection_view{impl_->collections[slot.index]};
}

/// @brief Use existing instance-bound ordered subscription lifetime rules.
subscription view_model::subscribe(collection_handle slot, std::shared_ptr<observer> listener)
{
    if (!impl_->owner() || !impl_->description.describe(slot))
    {
        return {};
    }

    return impl_->add(notification_kind::collection, slot.index, std::move(listener));
}

namespace
{
/// @brief Remaining model capacity and the incremental cost of one edit batch.
struct collection_cost
{
    std::size_t commands = 0;  ///< One command per edit.
    std::size_t arguments = 0; ///< Scalar values retained by the transaction.
    std::size_t bytes = 0;     ///< Text payload bytes.
};

/// @brief Count staged values and text against the remaining command budget.
bool fits(std::span<const collection_edit> edits, collection_cost remaining,
          collection_cost* output)
{
    auto& cost = *output;
    if (edits.size() > remaining.commands)
    {
        return false;
    }

    cost.commands = edits.size();
    for (const auto& edit : edits)
    {
        if (edit.record.fields.size() > remaining.arguments - cost.arguments)
        {
            return false;
        }

        cost.arguments += edit.record.fields.size();
        for (const auto& field : edit.record.fields)
        {
            if (const auto* text = std::get_if<std::string>(&field))
            {
                if (text->size() > remaining.bytes - cost.bytes)
                {
                    return false;
                }

                cost.bytes += text->size();
            }
        }
    }

    return true;
}
} // namespace

/// @brief Validate and stage every edit before publishing one indivisible queue record.
bool view_model::submit(collection_handle slot, std::span<const collection_edit> edits)
{
    if (!impl_->writable() || !impl_->description.describe(slot))
    {
        return false;
    }

    if (edits.empty())
    {
        return true;
    }

    const detail::flag_guard guard{impl_->admitting};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"mvvm.collection.admit", "mvvm.cpu"}};
    const auto& limits = impl_->limits;
    collection_cost cost;
    if (!fits(edits,
              {limits.max_commands - impl_->stats.commands,
               limits.max_arguments - impl_->admitted_arguments,
               limits.max_payload_bytes - impl_->payload_bytes},
              &cost))
    {
        scope.fail();
        return false;
    }

    auto previous = impl_->collections[slot.index];
    for (auto it = impl_->queue.rbegin(); it != impl_->queue.rend(); ++it)
    {
        if (it->kind == notification_kind::collection && it->index == slot.index)
        {
            previous = it->collection->after.data_;
            break;
        }
    }

    auto next_item = impl_->item_sequence;
    auto candidate =
        std::make_shared<detail::collection_data>(impl_->memory, impl_->description, slot);
    if (!impl_->reserve_bytes(previous->rows.size() * sizeof(item_handle)))
    {
        scope.fail();
        return false;
    }

    candidate->rows.assign(previous->rows.begin(), previous->rows.end());
    if (!impl_->reserve_bytes(previous->values.size() * sizeof(value)))
    {
        scope.fail();
        return false;
    }

    candidate->values.assign(previous->values.begin(), previous->values.end());
    auto event = std::make_shared<collection_notification>(
        collection_view{previous}, impl_->memory.get(), collection_view{candidate});
    if (!impl_->reserve_bytes(edits.size() * sizeof(collection_change)))
    {
        scope.fail();
        return false;
    }

    event->changes.reserve(edits.size());
    for (const auto& edit : edits)
    {
        if (edit.kind == collection_change_kind::inserted &&
            (!impl_->reserve_bytes(sizeof(item_handle)) ||
             !impl_->reserve_bytes(edit.record.fields.size() * sizeof(value))))
        {
            scope.fail();
            return false;
        }

        if (!detail::apply_collection_edit(*candidate, edit, impl_->instance, next_item,
                                           event->changes, impl_->layout->limits))
        {
            scope.fail();
            return false;
        }
    }

    if (!impl_->reserve_bytes(candidate->rows.size() *
                              sizeof(std::pair<std::uint64_t, std::size_t>)))
    {
        scope.fail();
        return false;
    }

    candidate->reindex();
    if (!event->changes.empty())
    {
        impl_->queue.push_back({notification_kind::collection, slot.index, 0, 0,
                                mutation_kind::assign, std::move(event)});
    }

    impl_->item_sequence = next_item;
    impl_->stats.commands += cost.commands;
    impl_->admitted_arguments += cost.arguments;
    impl_->payload_bytes += cost.bytes;
    ++impl_->segment;
    return true;
}
} // namespace atlas::mvvm
