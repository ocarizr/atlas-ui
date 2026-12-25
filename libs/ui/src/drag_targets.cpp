/** @file @brief Clipped hierarchical drop negotiation and deterministic cross-panel traversal. */
#include "drag_state.hpp"

namespace atlas::ui
{
/// @brief Bound candidate and policy work for this domain frame.
bool drag_drop_session::impl::visit()
{
    if (queries == limits.max_queries)
    {
        reject(frame_errc::capacity_exceeded);
        return false;
    }

    ++queries;
    return true;
}

/// @brief Intersect typed capabilities before asking a pure dynamic destination policy.
drag_operation drag_drop_session::impl::negotiate(const endpoint& candidate)
{
    if (!visit())
    {
        return drag_operation::none;
    }

    const auto* options = target_options(candidate);
    if (!valid(candidate) || !options || candidate.target == source.target ||
        std::find(options->types.begin(), options->types.end(), payload.type()) ==
            options->types.end())
    {
        return drag_operation::none;
    }

    const auto capabilities =
        static_cast<unsigned>(options->operations) & static_cast<unsigned>(offered.operations);
    auto operation = preferred;
    const auto supports = [&](drag_operation choice)
    {
        return choice != drag_operation::none &&
               (capabilities & static_cast<unsigned>(choice)) != 0;
    };
    if (operation == drag_operation::none)
    {
        operation = supports(drag_operation::copy) ? drag_operation::copy : drag_operation::move;
    }

    if (!supports(operation))
    {
        return drag_operation::none;
    }

    const auto old_operation = feedback.operation;
    const auto old_target = target;
    feedback.operation = operation;
    target = candidate;
    const auto response = emit(candidate, event_kind::drag_query);
    target = old_target;
    feedback.operation = old_operation;
    if (response.acceptance > drag_acceptance::reject || response.operation > drag_operation::move)
    {
        reject(frame_errc::invalid_request);
        return drag_operation::none;
    }

    if (!valid(candidate) || response.acceptance == drag_acceptance::reject)
    {
        return drag_operation::none;
    }

    if (response.operation != drag_operation::none)
    {
        if (!supports(response.operation) ||
            (preferred != drag_operation::none && response.operation != preferred))
        {
            return drag_operation::none;
        }

        operation = response.operation;
    }

    return operation;
}

/// @brief Notify ordered destination transitions without changing the layout tree.
void drag_drop_session::impl::select(endpoint candidate, drag_operation operation)
{
    feedback.candidate = candidate.target;
    if (target.target == candidate.target && target.lifetime.lock() == candidate.lifetime.lock())
    {
        feedback.operation = operation;
        if (candidate.target.generation)
        {
            (void)emit(target, event_kind::drag_over);
        }

        return;
    }

    const auto previous = target;
    target = std::move(candidate);
    feedback.target = target.target;
    feedback.operation = operation;
    if (feedback.keyboard)
    {
        if (auto* state = view(target))
        {
            if (const auto* region = state->region(target.target))
            {
                feedback.position = {region->bounds.x, region->bounds.y};
            }
        }
    }

    (void)emit(previous, event_kind::drag_leave);
    (void)emit(target, event_kind::drag_enter);
}

/// @brief Choose the deepest accepting ancestor of the frontmost clipped hit.
void drag_drop_session::impl::point(layout_point position)
{
    feedback.position = position;
    element_handle rejected;
    for (auto it = views.rbegin(); it != views.rend(); ++it)
    {
        const auto lease = it->lock();
        if (!lease || !lease->owner)
        {
            continue;
        }

        auto& input = *lease->owner;
        if (!visit())
        {
            return;
        }

        auto node = input.impl_->hit(position);
        if (!node.generation)
        {
            continue;
        }

        while (node.generation)
        {
            const auto candidate = capture(input, node);
            const auto operation = negotiate(candidate);
            if (!last)
            {
                return;
            }

            if (operation != drag_operation::none)
            {
                select(candidate, operation);
                return;
            }

            if (!rejected.generation)
            {
                const auto* options = target_options(candidate);
                if (options &&
                    std::ranges::find(options->types, payload.type()) != options->types.end())
                {
                    rejected = node;
                }
            }

            const auto* region = input.impl_->region(node);
            node = region ? region->parent : element_handle{};
        }

        // A frontmost hit occludes panels below even if none of its ancestors accepts.
        break;
    }

    select({}, drag_operation::none);
    feedback.candidate = rejected;
}

/// @brief Traverse eligible presented targets across all admitted panels.
void drag_drop_session::impl::next(bool previous)
{
    if (feedback.phase != drag_phase::dragging)
    {
        return;
    }

    endpoint first{}, final{}, before{}, after{};
    drag_operation first_op{}, last_op{}, before_op{}, after_op{};
    bool found = !target.target.generation;
    for (const auto& weak : views)
    {
        const auto lease = weak.lock();
        if (!lease || !lease->owner)
        {
            continue;
        }

        auto& input = *lease->owner;
        for (const auto& region : input.impl_->regions)
        {
            const auto candidate = capture(input, region.target);
            const auto operation = negotiate(candidate);
            if (!last)
            {
                return;
            }

            const auto visible = intersect_clip(region.bounds, region.clip);
            if (operation == drag_operation::none || visible.width <= 0 || visible.height <= 0)
            {
                continue;
            }

            if (!first.target.generation)
            {
                first = candidate;
                first_op = operation;
            }

            final = candidate;
            last_op = operation;
            const bool current = target.target == candidate.target &&
                                 target.lifetime.lock() == candidate.lifetime.lock();
            if (current)
            {
                found = true;
                continue;
            }

            if (!found || !target.target.generation)
            {
                before = candidate;
                before_op = operation;
            }

            if (found && !after.target.generation)
            {
                after = candidate;
                after_op = operation;
            }
        }
    }

    if (previous)
    {
        select(before.target.generation ? before : final,
               before.target.generation ? before_op : last_op);
    }
    else
    {
        select(after.target.generation ? after : first,
               after.target.generation ? after_op : first_op);
    }
}
} // namespace atlas::ui
