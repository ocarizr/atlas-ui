/** @file @brief Bounded transactional collection admission and owner publication. */
#include "runtime_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::mvvm
{
/// @brief Construct independent initial generations and allocator-retaining snapshots.
void view_model::impl::initialize_collections()
{
    collections.reserve(layout->source.collections.size());
    for (std::size_t i = 0; i < layout->source.collections.size(); ++i)
    {
        const collection_handle slot{description.identity(), static_cast<std::uint32_t>(i)};
        auto data = std::make_shared<detail::collection_data>(memory, description, slot);
        for (const auto& item : description.describe(slot).items)
        {
            data->rows.push_back({instance, slot, item.key, ++item_sequence});
            data->values.insert(data->values.end(), item.fields.begin(), item.fields.end());
        }

        data->reindex();
        collections.push_back(std::move(data));
    }
}

/// @brief Capture only committed state on the owner; the result may travel to workers.
collection_view view_model::capture(collection_handle slot) const
{
    impl_->owner();
    (void)impl_->description.describe(slot);
    return collection_view{impl_->collections[slot.index]};
}

/// @brief Use existing instance-bound ordered subscription lifetime rules.
subscription view_model::subscribe(collection_handle slot, std::shared_ptr<observer> listener)
{
    impl_->owner();
    (void)impl_->description.describe(slot);
    return impl_->add(notification_kind::collection, slot.index, std::move(listener));
}

/// @brief Validate and stage every edit before publishing one indivisible queue record.
void view_model::submit(collection_handle slot, std::span<const collection_edit> edits)
{
    impl_->writable();
    (void)impl_->description.describe(slot);
    if (edits.empty())
    {
        return;
    }

    const detail::flag_guard guard{impl_->admitting};
    const diagnostics::operation_scope scope{impl_->destinations,
                                             {"mvvm.collection.admit", "mvvm.cpu"}};
    const auto& limits = impl_->limits;
    if (edits.size() > limits.max_commands - impl_->stats.commands)
    {
        throw std::overflow_error("MVVM collection command budget exhausted");
    }

    std::size_t arguments = 0, bytes = 0;
    for (const auto& edit : edits)
    {
        if (edit.record.fields.size() >
            limits.max_arguments - impl_->admitted_arguments - arguments)
        {
            throw std::overflow_error("MVVM collection argument budget exhausted");
        }

        arguments += edit.record.fields.size();
        for (const auto& field : edit.record.fields)
        {
            if (const auto* text = std::get_if<std::string>(&field))
            {
                if (text->size() > limits.max_payload_bytes - impl_->payload_bytes - bytes)
                {
                    throw std::overflow_error("MVVM collection payload budget exhausted");
                }

                bytes += text->size();
            }
        }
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

    auto candidate =
        std::make_shared<detail::collection_data>(impl_->memory, impl_->description, slot);
    candidate->rows.assign(previous->rows.begin(), previous->rows.end());
    candidate->values.assign(previous->values.begin(), previous->values.end());
    auto event = std::make_shared<collection_notification>(
        collection_view{previous}, impl_->memory.get(), collection_view{candidate});
    event->changes.reserve(edits.size());
    for (const auto& edit : edits)
    {
        detail::apply_collection_edit(*candidate, edit, impl_->instance, impl_->item_sequence,
                                      event->changes, impl_->layout->limits);
    }

    candidate->reindex();
    if (!event->changes.empty())
    {
        impl_->queue.push_back({notification_kind::collection, slot.index, 0, 0,
                                mutation_kind::assign, std::move(event)});
    }

    impl_->stats.commands += edits.size();
    impl_->admitted_arguments += arguments;
    impl_->payload_bytes += bytes;
    ++impl_->segment;
}
} // namespace atlas::mvvm
