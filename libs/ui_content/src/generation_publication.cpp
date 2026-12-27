/** @file @brief Aggregate all-host generation planning and allocation-free owner publication. */
#include "generation_plan.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <limits>

namespace atlas::ui_content
{
namespace
{
/// @brief One owner guard covers factories, diagnostics and transaction unwinding.
struct generation_guard
{
    bool& busy; ///< Borrow mutable owner guard.

    explicit generation_guard(bool& value) : busy(value)
    {
        busy = true;
    } ///< Enter once.

    ~generation_guard()
    {
        busy = false;
    } ///< Restore on every failure and success.
};

/// @brief All storage and conversions are complete before publishing candidate state.
void commit_generation(detail::generation_candidate& candidate)
{
    auto& host = candidate.host;
    for (const auto& old : host.entries)
    {
        if (std::find(candidate.entries.begin(), candidate.entries.end(), old) ==
            candidate.entries.end())
        {
            old->active = false;
        }
    }

    host.entries.swap(candidate.entries);
    host.tickets.swap(candidate.tickets);
    host.selection.swap(candidate.selection);
    host.source = candidate.source;
    detail::commit_generation_window(candidate);
    host.pending.reset();
    host.dirty->value = false;
    host.dirty->source = false;
}

/// @brief Admit complete logical metadata and aggregate physical windows before any factory runs.
bool plan_generation(std::span<const std::unique_ptr<detail::generation_host>> hosts,
                     std::pmr::vector<detail::generation_candidate>& candidates,
                     const ui::element_tree& tree, const generation_limits& limits,
                     const std::shared_ptr<std::pmr::memory_resource>& memory)
{
    candidates.reserve(hosts.size());
    std::size_t logical_total = 0;
    for (const auto& host : hosts)
    {
        if (host->dirty->value)
        {
            candidates.emplace_back(*host, static_cast<std::size_t>(&host - hosts.data()),
                                    memory.get());
        }

        const auto logical = host->dirty->value
                                 ? detail::generation_count(*host, candidates.back().source)
                                 : host->stats.logical;
        if (logical > limits.max_logical_cells - logical_total)
        {
            return false;
        }

        logical_total += logical;
    }

    std::size_t total = 0;
    for (auto& candidate : candidates)
    {
        if (!detail::prepare_generation_window(candidate, tree, limits, memory))
        {
            return false;
        }
    }

    for (const auto& host : hosts)
    {
        const auto candidate = std::find_if(candidates.begin(), candidates.end(),
                                            [&](const auto& value)
                                            {
                                                return &value.host == host.get();
                                            });
        const auto count =
            candidate == candidates.end() ? host->entries.size() : candidate->range.size();
        if (count > limits.max_cells - total)
        {
            return false;
        }

        total += count;
    }

    return true;
}

/// @brief Recompute viewport dirtiness before deciding whether a transaction is required.
bool needs_publication(std::span<const std::unique_ptr<detail::generation_host>> hosts,
                       const ui::element_tree& tree)
{
    for (const auto& host : hosts)
    {
        if (host->virtualized)
        {
            const auto& state = *host->virtualized;
            const auto panel = tree.panel(host->target);
            const auto* scroll = std::get_if<ui::scroll_layout>(&panel);
            if (!scroll || scroll->offset.y != host->stats.offset ||
                state.requested_height != state.height || state.navigation->pending)
            {
                host->dirty->value = true;
            }
        }
    }

    return std::ranges::any_of(hosts,
                               [](const auto& host)
                               {
                                   return host->dirty->value;
                               });
}
} // namespace

/// @brief Stage every dirty host before publishing any of them.
bool generation_session::impl::publish(const std::stop_token& cancellation)
{
    if (cancellation.stop_requested())
    {
        return false;
    }

    if (!needs_publication(hosts, tree))
    {
        return true;
    }

    std::pmr::vector<detail::generation_candidate> candidates(
        std::initializer_list<detail::generation_candidate>{}, memory.get());
    if (publication == std::numeric_limits<std::uint64_t>::max())
    {
        return false;
    }

    if (!plan_generation(hosts, candidates, tree, limits, memory))
    {
        return false;
    }

    if (cancellation.stop_requested())
    {
        return false;
    }

    if (candidates.empty())
    {
        return true;
    }

    const auto focused = input.focused();
    std::pmr::vector<ui::element_handle> focused_ancestors(0, memory.get());
    for (auto target = focused; target.generation; target = tree.parent(target))
    {
        focused_ancestors.push_back(target);
    }

    auto next_focus = pending_focus;
    auto restore_focus = restore;
    ui::subtree_transaction edit{tree, input};
    if (!edit.valid())
    {
        return false;
    }

    if (!edit.tree().commands().begin_frame(1))
    {
        return false;
    }

    for (auto& candidate : candidates)
    {
        if (const auto fallback = detail::stage_generation(candidate, edit, limits, session, serial,
                                                           focused_ancestors))
        {
            next_focus = *fallback;
            restore_focus = true;
        }

        if (candidate.rejected)
        {
            return false;
        }
    }

    const auto batch = edit.tree().commands().seal();
    if (!batch.status() || !edit.tree().apply(batch))
    {
        return false;
    }

    if (cancellation.stop_requested())
    {
        return false;
    }

    if (!edit.commit())
    {
        return false;
    }

    for (auto& candidate : candidates)
    {
        commit_generation(candidate);
    }

    pending_focus = next_focus;
    restore = restore_focus;
    ++publication;
    return true;
}

/// @brief Synchronization is explicit and occurs between normal scalar/input frame boundaries.
bool generation_session::synchronize(const std::stop_token& cancellation)
{
    if (!impl_->check())
    {
        return false;
    }

    const generation_guard guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.content.generate", "ui.content"}};
    const bool published = impl_->publish(cancellation);
    if (!published)
    {
        scope.fail();
    }

    return published;
}
} // namespace atlas::ui_content
