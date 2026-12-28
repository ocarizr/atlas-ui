/** @file @brief Isolated native entry construction and retained input resource ownership. */
#include "generation_state.hpp"
#include <algorithm>

namespace atlas::ui_content
{
namespace
{
/// @brief Input retains entry leases through deferred disable/end without owning the session.
class generation_handler final : public ui::input_handler
{
  public:
    generation_handler(std::shared_ptr<ui::input_handler> handler,
                       std::shared_ptr<detail::generation_entry> entry)
        : handler_(std::move(handler)), entry_(std::move(entry))
    {
    } ///< Retain both cleanup owners.

    ui::event_response on_event(const ui::routed_event& event,
                                ui::command_buffer& commands) override
    {
        const bool cleanup =
            event.kind == ui::event_kind::disable || event.kind == ui::event_kind::end;
        if (entry_->active && entry_->navigation && entry_->navigation->active)
        {
            auto& navigation = *entry_->navigation;
            if (event.kind == ui::event_kind::focus_gained)
            {
                navigation.focused = entry_->ticket.item;
                navigation.index = entry_->index;
                navigation.pending.reset();
                const auto named = std::find_if(entry_->names.begin(), entry_->names.end(),
                                                [&](const auto& name)
                                                {
                                                    return name.second == event.target;
                                                });
                navigation.descendant = named == entry_->names.end() ? std::string{} : named->first;
            }

            if (event.kind == ui::event_kind::focus_lost && event.target_alive &&
                !navigation.restoring)
            {
                navigation.focused.reset();
                navigation.pending.reset();
                navigation.descendant.clear();
            }
        }

        return handler_ && (entry_->active || cleanup) ? handler_->on_event(event, commands)
                                                       : ui::event_response{};
    } ///< Forward serial input and lifecycle callbacks while retaining entry resources.
  private:
    std::shared_ptr<ui::input_handler> handler_;      ///< Optional authored/native behavior.
    std::shared_ptr<detail::generation_entry> entry_; ///< Retirement lease.
};
} // namespace

/// @brief One facade exists only for one create/refresh call.
entry_context::entry_context(detail::entry_draft& state) : state_(state)
{
}

/// @brief Factories edit the aggregate unpublished tree.
ui::element_tree& entry_context::tree() const
{
    return state_.edit.tree();
}

/// @brief Reuse input configuration validators inside the same unpublished transaction.
ui::input_session& entry_context::input() const
{
    if (!state_.creating)
    {
        state_.rejected = true;
    }

    return state_.edit.input();
}

/// @brief Translate the entry's future live root into this private draft.
ui::element_handle entry_context::root() const
{
    return state_.edit.staged(state_.entry->ticket.root);
}

/// @brief One immutable capture is shared by all entries of this candidate host.
const mvvm::collection_view& entry_context::source() const
{
    return state_.source;
}

/// @brief Absence is explicit and never represented by a synthetic item key.
std::optional<mvvm::item_handle> entry_context::item() const
{
    return state_.entry->ticket.item;
}

/// @brief Tickets are accepted only after the complete publication succeeds.
entry_ticket entry_context::ticket() const
{
    return state_.entry->ticket;
}

/// @brief Propagate a rejected route or callback to the unpublished generation draft.
void entry_context::reject() noexcept
{
    state_.rejected = true;
}

/// @brief Bind a local name or reject the draft on invalid or duplicate names.
void entry_context::name(std::string id, ui::element_handle target)
{
    if (!state_.require_local(target))
    {
        reject();
        return;
    }

    if (!state_.creating || id.empty() || id.size() > 64 ||
        state_.entry->names.size() >= state_.limits.max_nodes_per_cell ||
        !state_.entry->names.emplace(std::move(id), state_.edit.published(target)).second)
    {
        reject();
        return;
    }
}

/// @brief Scoped lookup never crosses another entry's local namespace.
ui::element_handle entry_context::find(std::string_view id) const
{
    const auto found = state_.entry->names.find(std::string{id});
    if (found == state_.entry->names.end())
    {
        state_.rejected = true;
        return {};
    }

    return state_.edit.staged(found->second);
}

/// @brief Stage property writes only against this root or its descendants.
void entry_context::set(ui::element_handle target, ui::property property, ui::property_value value)
{
    if (!state_.require_local(target))
    {
        reject();
        return;
    }

    if (!tree().commands().set(target, property, std::move(value), 1))
    {
        reject();
    }
}

/// @brief Empty cells have no input registrations; present cells retain bounded cleanup leases.
void entry_context::bind(ui::element_handle target, std::shared_ptr<ui::input_handler> handler,
                         ui::interaction_options options)
{
    if (!state_.require_local(target))
    {
        reject();
        return;
    }

    if (!state_.creating || state_.entry->bindings.size() >= state_.limits.max_bindings_per_cell)
    {
        reject();
        return;
    }

    if (!item() && !state_.placement)
    {
        return;
    }

    // An empty application callback still installs the entry's focus and lifetime handler.
    if (!state_.edit.bind(target,
                          std::make_shared<generation_handler>(std::move(handler), state_.entry),
                          options))
    {
        reject();
        return;
    }

    state_.entry->bindings.push_back(state_.edit.published(target));
    state_.entry->root_bound |= target == root();
}

/// @brief RAII state is installed only on a new unpublished entry.
void entry_context::retain(std::shared_ptr<void> resource)
{
    if (!state_.creating || !resource ||
        state_.entry->resources.size() >= state_.limits.max_resources_per_cell)
    {
        reject();
        return;
    }

    state_.entry->resources.push_back(std::move(resource));
}

/// @brief Refresh can read entry-local state without replacing the publication lease.
std::shared_ptr<void> entry_context::resource(std::size_t index) const
{
    if (index >= state_.entry->resources.size())
    {
        state_.rejected = true;
        return {};
    }

    return state_.entry->resources[index];
}
} // namespace atlas::ui_content

namespace atlas::ui_content::detail
{
/// @brief Reject out-of-subtree targets before command or input admission.
bool entry_draft::require_local(ui::element_handle target) const
{
    if (rejected || !edit.tree().contains(target))
    {
        return false;
    }

    const auto root = edit.staged(entry->ticket.root);
    while (target.generation && target != root)
    {
        target = edit.tree().parent(target);
    }

    return target == root;
}

/// @brief Full insertion identity distinguishes removal from same-key reinsertion.
bool generation_contains(const mvvm::collection_view& source, mvvm::item_handle item)
{
    return item.generation && source.find(item.key) == item;
}
} // namespace atlas::ui_content::detail
