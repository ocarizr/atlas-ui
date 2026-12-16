/** @file @brief Logical virtual navigation never calls models or mutates a live tree during input.
 */
#include "generation_virtual_state.hpp"
#include <atlas/input/key.hpp>

#include <algorithm>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Match the existing vertical-list semantic and portable keyboard vocabulary.
int movement(const ui::routed_event& event, const ui::scroll_navigation_actions& actions)
{
    if (event.kind == ui::event_kind::key_down)
    {
        if (event.key == static_cast<unsigned>(input::key::up))
        {
            return -1;
        }

        if (event.key == static_cast<unsigned>(input::key::down))
        {
            return 1;
        }

        if (event.key == static_cast<unsigned>(input::key::home))
        {
            return -2;
        }

        if (event.key == static_cast<unsigned>(input::key::end))
        {
            return 2;
        }
    }

    if (event.kind == ui::event_kind::action && event.action &&
        event.action->phase == input::action_phase::performed)
    {
        const auto id = event.action->action;
        if (id && id == actions.previous)
        {
            return -1;
        }

        if (id && id == actions.next)
        {
            return 1;
        }

        if (id && id == actions.first)
        {
            return -2;
        }

        if (id && id == actions.last)
        {
            return 2;
        }
    }

    return 0;
}

/// @brief The viewport proxies offscreen focus and defers logical navigation until publication.
class virtual_generation_handler final : public ui::input_handler
{
  public:
    explicit virtual_generation_handler(std::shared_ptr<generation_navigation> state)
        : state_(std::move(state))
    {
    } ///< Retain only owner-local immutable source metadata.

    ui::event_response on_event(const ui::routed_event& event, ui::command_buffer&) override
    {
        if (!state_->active)
        {
            return {};
        }

        if (event.kind == ui::event_kind::focus_lost && event.target_alive && !state_->restoring)
        {
            state_->focused.reset();
            state_->pending.reset();
            state_->descendant.clear();
        }

        const auto& source = state_->source;
        if (!source || !state_->available)
        {
            return {};
        }

        const auto move = movement(event, state_->actions);
        if (move)
        {
            auto index = state_->pending ? state_->pending_index : state_->index;
            if (move == -2 || (!state_->focused && !state_->pending && move != 2))
            {
                index = 0;
            }
            else if (move == 2)
            {
                index = state_->available - 1;
            }
            else if (move < 0)
            {
                index -= index ? 1 : 0;
            }
            else
            {
                index = std::min(index + 1, state_->available - 1);
            }

            state_->pending_index = index;
            state_->pending = source->item(index);
            return {.stop = true};
        }

        const bool activation =
            event.kind == ui::event_kind::key_down || event.kind == ui::event_kind::key_up ||
            event.kind == ui::event_kind::action || event.kind == ui::event_kind::activate;
        return {.stop = state_->pending.has_value() && activation};
    } ///< No physical neighbor can activate while a logical reveal remains pending.
  private:
    std::shared_ptr<generation_navigation> state_; ///< Outlives retired viewport callbacks.
};
} // namespace

/// @brief Create one bounded input registration per virtual host, not per source record.
std::shared_ptr<ui::input_handler>
generation_navigation_handler(std::shared_ptr<generation_navigation> state)
{
    return std::make_shared<virtual_generation_handler>(std::move(state));
}
} // namespace atlas::ui_content::detail
