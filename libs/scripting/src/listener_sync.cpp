/** @file @brief Apply script listener edits outside model notification traversal. */
#include "domain_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::scripting
{
/// @brief Additions are pre-admitted before removals; a failed admission retires its new prefix.
bool session::impl::synchronize_listeners()
{
    if (!available())
    {
        return false;
    }

    if (listener_changes.empty())
    {
        return true;
    }

    std::vector<std::uint64_t> added;
    added.reserve(listener_changes.size());
    bool accepted = true;
    {
        for (const auto& change : listener_changes)
        {
            if (!change.handler.empty())
            {
                if (!watch(change.slot, change.handler, change.token))
                {
                    accepted = false;
                    break;
                }

                added.push_back(change.token);
            }
        }
    }
    if (!accepted)
    {
        for (auto identity : added)
        {
            auto found = std::find_if(watches.begin(), watches.end(),
                                      [identity](const auto& item)
                                      {
                                          return item.id == identity;
                                      });
            if (found != watches.end())
            {
                found->source->unsubscribe(found->token);
                watches.erase(found);
            }
        }

        listener_changes.clear();
        fail();
        return false;
    }

    for (const auto& change : listener_changes)
    {
        if (!change.handler.empty())
        {
            continue;
        }

        auto found = std::find_if(watches.begin(), watches.end(),
                                  [&](const auto& item)
                                  {
                                      return item.id == change.token;
                                  });
        if (found != watches.end() && !found->authored)
        {
            found->source->unsubscribe(found->token);
            watches.erase(found);
        }
    }

    listener_changes.clear();
    return true;
}

/// @brief The host selects the safe boundary; Lua never flushes or changes traversal recursively.
bool session::synchronize()
{
    return impl_->synchronize_listeners();
}

/// @brief Commit each batch in registration order and preserve the failure latch on refusal.
script_result<void> domain::try_synchronize() noexcept
{
    if (!impl_->available())
    {
        return script_result<void>::failure();
    }

    return detail::checked_operation<void>(
        [&](detail::failure_slot failure)
        {
            const detail::busy_guard guard{impl_->busy};
            diagnostics::operation_measurement scope{
                impl_->destinations, {"script.domain.listeners", "script.dispatch"}};
            for (auto& entry : impl_->entries)
            {
                if (entry.enabled && (!entry.behavior->impl_->available() ||
                                      !entry.behavior->impl_->synchronize_listeners()))
                {
                    scope.fail();
                    failure->emplace();
                    return;
                }
            }
        });
}

/// @brief Apply enabled instances in deterministic registration order between model flushes.
bool domain::synchronize()
{
    return try_synchronize().has_value();
}
} // namespace atlas::scripting
