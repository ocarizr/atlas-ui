/** @file @brief Visible-range admission, logical anchor preservation and joined immutable work. */
#include "virtual_list_state.hpp"
#include <atlas/ui/virtual_range.hpp>
#include <cmath>

namespace atlas::ui
{
/// @brief Preserve logical anchors, resolve requested focus and clamp the new source range.
std::optional<float> virtual_list::impl::offset(const item_source& source, float height) const
{
    const auto old = navigation->source;
    auto position = std::get<scroll_layout>(tree.panel(viewport)).offset.y;
    const auto range = std::max(0.0F, source.extent() - height);
    if (old && old.get() != &source && old->count() && position == previous_offset)
    {
        const auto anchor_index = std::min(old->locate(previous_offset), old->count() - 1);
        const auto anchor = old->item(anchor_index);
        const auto replacement = source.find(anchor.key);
        if (source.count())
        {
            const auto index = replacement.value_or(std::min(anchor_index, source.count() - 1));
            position =
                source.item(index).offset + (replacement ? previous_offset - anchor.offset : 0);
        }

        if (previous_offset > 0 &&
            previous_offset == std::max(0.0F, old->extent() - previous_height))
        {
            position = range;
        }
    }

    if (navigation->pending)
    {
        auto found = source.find(*navigation->pending);
        if (!found)
        {
            const auto previous = old ? old->find(*navigation->pending) : std::nullopt;
            if (!previous)
            {
                return std::nullopt;
            }

            if (!source.count())
            {
                return 0.0F;
            }

            found = std::min(*previous, source.count() - 1);
        }

        const auto target = source.item(*found);
        if (*found == 0 || target.height > height || target.offset < position)
        {
            position = target.offset;
        }
        else if (*found + 1 == source.count())
        {
            position = range;
        }
        else if (target.offset + target.height > position + height)
        {
            position = target.offset + target.height - height;
        }
    }

    return std::clamp(position, 0.0F, range);
}

namespace
{
/// @brief Borrowed immutable source outlives the joined phase; no row/tree ownership crosses jobs.
struct item_request
{
    const item_source* source = nullptr; ///< Stable source retained by publish until join.
    std::size_t index = 0;               ///< Bounded visible/overscan index.
};

/// @brief Exclusive numeric outputs with cancellation checkpoints and no live UI access.
void describe_rows(const phase_range<item_request, realized_row>& range)
{
    for (std::size_t i = 0; i < range.inputs.size(); ++i)
    {
        if (range.cancelled())
        {
            return;
        }

        const auto& request = range.inputs[i];
        range.outputs[i] = {request.index, request.source->item(request.index), {}};
    }
}
} // namespace

/// @brief Admit a bounded visible range, join metadata work and publish tree and handlers together.
frame_status virtual_list::impl::publish(std::shared_ptr<const item_source> source, float height,
                                         const jobs::job_options& options)
{
    if (const auto status = detail::input_edit::require_idle(input); !status)
    {
        return status;
    }

    if (options.cancellation.stop_requested())
    {
        return {frame_errc::cancelled};
    }

    const auto selected = offset(*source, height);
    if (!selected)
    {
        return {frame_errc::invalid_request};
    }

    const auto position = *selected;
    const auto range =
        visible_vertical_range(*source, position, height, limits.overscan, limits.max_realized);
    if (!range.status)
    {
        return range.status;
    }

    const auto first = range.first;
    const auto last = range.last;

    const auto policy = std::get<scroll_layout>(tree.panel(viewport));
    if (source == navigation->source && height == previous_height && policy.offset.y == position &&
        rows.size() == last - first && (rows.empty() || rows.front().index == first))
    {
        if (navigation->pending)
        {
            navigation->focused = *navigation->pending;
        }

        navigation->pending.reset();
        stats.created = 0;
        stats.reused = rows.size();
        stats.admitted_jobs = 0;
        previous_offset = position;
        return {};
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        return {frame_errc::storage_exhausted};
    }

    std::pmr::vector<item_request> requests(0, memory.get());
    requests.reserve(last - first);
    for (auto i = first; i < last; ++i)
    {
        requests.push_back({source.get(), i});
    }

    if (frame == std::numeric_limits<std::uint64_t>::max())
    {
        return {frame_errc::capacity_exceeded};
    }

    if (const auto status = work.begin_frame(++frame, options); !status)
    {
        return status;
    }

    const auto described = work.run_phase<realized_row>(
        "virtual.rows", std::span<const item_request>{requests}, describe_rows);
    if (!described.status())
    {
        return described.status();
    }

    if (const auto status = work.end_frame(); !status)
    {
        return status;
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        return {frame_errc::storage_exhausted};
    }

    std::pmr::vector<realized_row> prepared(described.values().begin(), described.values().end(),
                                            memory.get());
    return commit_rows(std::move(source), {position, height}, prepared, options);
}

/// @brief Publish completely staged bindings and rows, retaining source and focus on any failure.
frame_status virtual_list::impl::commit_rows(std::shared_ptr<const item_source> source,
                                             virtual_window view,
                                             std::pmr::vector<realized_row>& prepared,
                                             const jobs::job_options& options)
{
    if (!detail::preparation_limit::admit(memory.get()))
    {
        return {frame_errc::storage_exhausted};
    }

    std::pmr::vector<std::shared_ptr<detail::row_lease>> retained(0, memory.get());
    retained.reserve(prepared.size());
    auto focus = navigation->pending.value_or(navigation->focused);
    if (focus && !source->find(focus))
    {
        const auto old_index = navigation->source ? navigation->source->find(focus).value_or(0) : 0;
        focus = source->count() ? source->item(std::min(old_index, source->count() - 1)).key : 0;
    }

    detail::input_edit bindings{input};
    if (!bindings.status())
    {
        return bindings.status();
    }

    detail::tree_edit edit{tree};
    if (!edit.status())
    {
        return edit.status();
    }

    element_handle candidate_content{};
    if (const auto status =
            stage(candidate_content, edit, bindings, prepared, source->extent(), retained);
        !status)
    {
        return status;
    }

    auto panel = std::get<scroll_layout>(edit.draft().panel(edit.staged(viewport)));
    panel.offset.y = view.offset;
    if (const auto status = edit.draft().set_panel(edit.staged(viewport), panel); !status)
    {
        return status;
    }

    if (options.cancellation.stop_requested())
    {
        return {frame_errc::cancelled};
    }

    if (const auto status = edit.commit(); !status)
    {
        return status;
    }

    bindings.commit();
    content = candidate_content;
    stats = {source->count(),
             prepared.size(),
             0,
             0,
             work.statistics().admitted_jobs,
             prepared.capacity() * sizeof(realized_row) +
                 retained.capacity() * sizeof(leases.front())};
    for (const auto& row : prepared)
    {
        const bool reused = std::any_of(rows.begin(), rows.end(),
                                        [&](const auto& old)
                                        {
                                            return old.ticket == row.ticket;
                                        });
        if (reused)
        {
            ++stats.reused;
        }
        else
        {
            ++stats.created;
        }
    }

    rows.swap(prepared);
    leases.swap(retained);
    navigation->source = std::move(source);
    navigation->focused = focus;
    navigation->pending.reset();
    previous_offset = view.offset;
    previous_height = view.height;
    return {};
}
} // namespace atlas::ui
