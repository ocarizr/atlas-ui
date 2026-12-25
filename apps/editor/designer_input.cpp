/** @file @brief Route typed hierarchy drag offers and keyboard input for Designer drafts. */
#include "designer_authoring.hpp"
#include "designer_hierarchy.hpp"
#include "editor_text_field.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Evaluate the candidate using the same rules as the command.
std::string drop_reason(const document_session& session, const control_action& action,
                        const ui::drag_payload& payload)
{
    if (payload.type() == designer_hierarchy::builtin_payload)
    {
        return action.delta == 0 && designer_hierarchy::builtin(payload.text())
                   ? session.insertion_rejection(action.target)
                   : "Choose a container row for a new element";
    }

    if (payload.type() == widget_payload)
    {
        const auto parsed = assets::try_parse_id(payload.text());
        if (!parsed.has_value())
        {
            return "Invalid widget identity";
        }

        return action.delta == 0
                   ? session.widget_rejection({*parsed.value_if(), assets::asset_type::widget},
                                              action.target)
                   : "Choose a container row for a new widget";
    }

    return session.move_rejection(payload.text(), action.target,
                                  designer_hierarchy::position(action.delta));
}

/// @brief Test a logical pointer against a dock rectangle.
bool contains(ui::layout_rect rect, input::input_value point)
{
    return point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.width &&
           point.y < rect.y + rect.height;
}
} // namespace

/// @brief Attach structural preflight to the window drag domain.
void designer_authoring::configure_drop(control& target, const document_session& session)
{
    target.destination = ui::drop_target_options{{std::string{designer_hierarchy::element_payload},
                                                  std::string{designer_hierarchy::builtin_payload},
                                                  std::string{widget_payload}},
                                                 ui::drag_operations::copy_move};
    target.accepts = [&session, action = target.action](const ui::drag_event& event)
    {
        return drop_reason(session, action, event.payload).empty();
    };
}

/// @brief Validate a released offer before publishing its document revision.
bool designer_authoring::drop(const control_action& target, const ui::drop_request& request,
                              document_session& session, std::string& status)
{
    status = drop_reason(session, target, request.payload);
    if (!status.empty())
    {
        return false;
    }

    if (request.payload.type() == designer_hierarchy::builtin_payload)
    {
        const auto type = designer_hierarchy::builtin(request.payload.text());
        return type && session.insert_element(*type, target.target);
    }

    if (request.payload.type() == widget_payload)
    {
        const auto parsed = assets::try_parse_id(request.payload.text());
        if (!parsed.has_value())
        {
            status = "Invalid widget identity";
            return false;
        }

        return place_widget({*parsed.value_if(), assets::asset_type::widget}, target.target,
                            session, status);
    }

    return session.move_element(request.payload.text(), target.target,
                                designer_hierarchy::position(target.delta));
}

/// @brief Reuse the exact structural policy for the on-screen pointer hint.
std::string designer_authoring::describe_drop(const control_action& target,
                                              const ui::drag_payload& payload,
                                              const document_session& session) const
{
    if (payload.type() != designer_hierarchy::builtin_payload &&
        payload.type() != designer_hierarchy::element_payload && payload.type() != widget_payload)
    {
        return {};
    }

    if (target.kind != control_kind::select && target.kind != control_kind::designer_drop)
    {
        return "Choose a hierarchy destination";
    }

    const auto reason = drop_reason(session, target, payload);
    const auto placement = target.delta < 0 ? "Before " : target.delta > 0 ? "After " : "Inside ";
    return placement + target.target + (reason.empty() ? "" : " | " + reason);
}

/// @brief Consume the draft owner’s keyboard events and forward the rest.
bool designer_authoring::input(std::span<const input::event> events,
                               std::vector<input::event>& forwarded, document_session& session,
                               ui::layout_rect hierarchy, float scale, std::string& status)
{
    bool changed = false;
    for (auto event : events)
    {
        const auto key = static_cast<input::key>(event.control);
        const bool keyboard = event.device.kind == input::device_kind::keyboard &&
                              event.kind == input::event_kind::control_changed;
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset)
        {
            control_ = shift_ = false;
        }
        else if (keyboard && key == input::key::control)
        {
            control_ = event.value.x != 0;
        }
        else if (keyboard && key == input::key::shift)
        {
            shift_ = event.value.x != 0;
        }

        if (event.kind == input::event_kind::pointer_scroll &&
            contains(hierarchy, {event.position.x / scale, event.position.y / scale}))
        {
            offset_ = event.value.y > 0 ? offset_ + 1 : offset_ - std::min(offset_, std::size_t{1});
            changed = true;
            continue;
        }

        if (editing_.empty())
        {
            forwarded.push_back(event);
            continue;
        }

        if (event.kind == input::event_kind::text_input)
        {
            changed |= draft_.append(static_cast<char32_t>(event.control));
        }
        else if (keyboard)
        {
            if (event.value.x != 0 && key == input::key::enter)
            {
                if (editing_ == "search")
                {
                    search_ = draft_.value();
                    offset_ = 0;
                }
                else
                {
                    commit_field(session, status);
                }

                editing_.clear();
                changed = true;
            }
            else if (event.value.x != 0 && key == input::key::escape)
            {
                editing_.clear();
                changed = true;
            }
            else if (event.value.x != 0 && key == input::key::tab)
            {
                editing_.clear();
                forwarded.push_back(event);
                changed = true;
            }
            else if (event.value.x != 0)
            {
                changed |= edit_field_key(draft_, key, control_, shift_, clipboard_, status);
            }
        }
        else
        {
            if (event.kind == input::event_kind::focus_lost ||
                event.kind == input::event_kind::source_reset ||
                (event.device.kind == input::device_kind::pointer &&
                 event.kind == input::event_kind::control_changed && event.value.x > 0))
            {
                editing_.clear();
                changed = true;
            }

            forwarded.push_back(event);
        }
    }

    return changed;
}
} // namespace atlas::editor
