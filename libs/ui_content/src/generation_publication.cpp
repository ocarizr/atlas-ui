/** @file @brief Aggregate all-host generation planning and allocation-free owner publication. */
#include "generation_plan.hpp"
#include <algorithm>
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
    host.pending.reset();
    host.dirty->value = false;
}
} // namespace

/// @brief Stage every dirty host before publishing any of them.
void generation_session::impl::publish(const std::stop_token& cancellation)
{
    if (cancellation.stop_requested())
    {
        throw jobs::job_cancelled{};
    }

    if (std::none_of(hosts.begin(), hosts.end(),
                     [](const auto& host)
                     {
                         return host->dirty->value;
                     }))
    {
        return;
    }

    // The initializer-list overload lets debug iterator proxy allocation failures unwind.
    std::pmr::vector<detail::generation_candidate> candidates(
        std::initializer_list<detail::generation_candidate>{}, memory.get());
    if (publication == std::numeric_limits<std::uint64_t>::max())
    {
        throw std::overflow_error("generated publication identities exhausted");
    }

    candidates.reserve(hosts.size());
    std::size_t total = 0;
    for (const auto& host : hosts)
    {
        if (host->dirty->value)
        {
            candidates.emplace_back(*host, static_cast<std::size_t>(&host - hosts.data()),
                                    memory.get());
        }

        const auto count = host->dirty->value
                               ? detail::generation_count(*host, candidates.back().source)
                               : host->entries.size();
        if (count > limits.max_cells - total)
        {
            throw std::overflow_error("generated cell admission exhausted");
        }

        total += count;
    }

    if (cancellation.stop_requested())
    {
        throw jobs::job_cancelled{};
    }

    if (candidates.empty())
    {
        return;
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
    edit.tree().commands().begin_frame(1);
    for (auto& candidate : candidates)
    {
        if (const auto fallback = detail::stage_generation(candidate, edit, limits, session, serial,
                                                           focused_ancestors))
        {
            next_focus = *fallback;
            restore_focus = true;
        }
    }

    edit.tree().apply(edit.tree().commands().seal());
    if (cancellation.stop_requested())
    {
        throw jobs::job_cancelled{};
    }

    edit.commit();
    for (auto& candidate : candidates)
    {
        commit_generation(candidate);
    }

    pending_focus = next_focus;
    restore = restore_focus;
    ++publication;
}

/// @brief Synchronization is explicit and occurs between normal scalar/input frame boundaries.
void generation_session::synchronize(const std::stop_token& cancellation)
{
    impl_->check();
    const generation_guard guard{impl_->busy};
    const diagnostics::operation_scope scope{impl_->destinations,
                                             {"ui.content.generate", "ui.content"}};
    impl_->publish(cancellation);
}
} // namespace atlas::ui_content
