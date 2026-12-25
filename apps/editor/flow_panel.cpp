/** @file @brief Graph controls and platform-independent input on the editor coordinator. */
#include "flow_panel.hpp"
#include "editor_text_field.hpp"
#include "flow_values.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::editor
{
/// @brief Resolve graph ribbon availability from the graph's own retained history.
const editor_flow::session& flow_panel::history() const
{
    return document_.edit();
}

/// @brief Borrow graph persistence and retain portable view/input and isolated registry state.
flow_panel::flow_panel(editor_flow::persistence& document, diagnostics::services sinks,
                       asset_repository* repository,
                       std::shared_ptr<std::pmr::memory_resource> memory,
                       const std::string& identity_scope)
    : document_{document}, tool_{document.edit(), identity_scope}, canvas_{tool_, sinks, memory},
      sinks_{std::move(sinks)}, repository_{repository}, registry_{{}, std::move(memory), sinks_}
{
}

/// @brief Cancel captured canvas edits before leaving the workspace.
void flow_panel::activate(bool active)
{
    if (visible && !active)
    {
        canvas_.cancel_gesture();
        context_at_.reset();
        editing_.clear();
        extend_ = pan_ = control_held_ = false;
    }

    visible = active;
}

/// @brief Discover descriptors from registered immutable sources without invoking behavior.
void flow_panel::register_module(std::span<const scripting::source_asset> sources,
                                 scripting::callable_module entry)
{
    for (const auto& source : sources)
    {
        registry_.register_source(source);
    }

    registry_.load_callable_module(entry);
    descriptors_ = registry_.callable_descriptors();
    for (const auto& source : sources)
    {
        std::erase_if(preview_sources_,
                      [&](const auto& old)
                      {
                          return old.identity == source.identity;
                      });
        preview_sources_.push_back(source);
    }

    std::erase_if(preview_modules_,
                  [&](const auto& old)
                  {
                      return old.source == entry.source;
                  });
    preview_modules_.push_back(std::move(entry));
}

/// @brief Preserve graph changes through the independent atomic recovery contract.
void flow_panel::checkpoint()
{
    const auto& source = document_.edit().current();
    const auto& graph = source.graph;
    const bool empty = graph.screens.empty() && graph.transitions.empty() &&
                       graph.parameters.empty() && graph.regions.size() == 1 &&
                       graph.regions.front().owner.empty() && graph.regions.front().host.empty() &&
                       graph.regions.front().initial.empty() && source.layout.empty() &&
                       source.conditions.empty();
    if (empty && document_.pristine_creation())
    {
        document_.discard_recovery();
        return;
    }

    document_.checkpoint();
}

/// @brief Materialize a semantic editor command as a regular Atlas control.
void flow_panel::button(std::vector<control>& rows, std::string title, std::string command)
{
    rows.push_back(
        {{}, {0.14F, 0.21F, 0.30F, 1}, std::move(title), {control_kind::flow, std::move(command)}});
}

/// @brief Store one deferred validated field writer for the current inspector snapshot.
void flow_panel::field(std::vector<control>& rows, const std::string& key, std::string title,
                       const std::string& value, field_writer write)
{
    fields_.insert_or_assign(key, std::pair{value, std::move(write)});
    button(rows, std::move(title) + ": " + (editing_ == key ? std::string{text_.value()} : value),
           "field:" + key);
}

/// @brief Add an immediate bounded inspector mutation outside Atlas callbacks.
void flow_panel::operation(std::vector<control>& rows, std::string title, const std::string& key,
                           field_writer apply)
{
    fields_.insert_or_assign(key, std::pair{std::string{}, std::move(apply)});
    button(rows, std::move(title), "apply:" + key);
}

/// @brief Start with an owned text copy, preserving authored values until explicit confirmation.
void flow_panel::edit_field(std::string_view key)
{
    const auto found = fields_.find(std::string{key});
    if (found == fields_.end())
    {
        throw std::invalid_argument("Inspector changed; select the field again");
    }

    if (!admit_field(text_.begin(found->second.first), status_))
    {
        diagnostics_open_ = true;
        diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow", status_);
        return;
    }

    text_.select_all();
    editing_ = key;
}

/// @brief Keep failed text edits visible while preserving the previous valid source revision.
void flow_panel::commit_field()
{
    const auto found = fields_.find(editing_);
    if (found == fields_.end())
    {
        throw std::invalid_argument("Inspector field is no longer available");
    }

    found->second.second(std::string{text_.value()});
    editing_.clear();
}

/// @brief Keep the last admitted number if the next step no longer fits.
void flow_panel::step_field(int direction)
{
    if (!admit_field(text_.begin(step_flow_number(text_.value(), direction)), status_))
    {
        diagnostics_open_ = true;
        diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow", status_);
    }
}

/// @brief Stage bounded field text and modifier changes without entering Atlas callbacks.
bool flow_panel::key_input(std::uint32_t key, bool pressed)
{
    if (key == static_cast<unsigned>(input::key::control))
    {
        control_held_ = pressed;
        return false;
    }

    bool changed = false;
    if (!pressed && key == 'M')
    {
        extend_ = false;
    }

    if (!pressed && key == static_cast<unsigned>(input::key::space))
    {
        pan_ = false;
    }

    if (editing_.empty())
    {
        if (pressed && key == static_cast<unsigned>(input::key::escape))
        {
            canvas_.cancel_gesture();
            context_at_.reset();
            return true;
        }

        if (key == 'M')
        {
            extend_ = pressed;
        }

        if (key == static_cast<unsigned>(input::key::space))
        {
            pan_ = pressed;
        }
    }
    else if (pressed)
    {
        try
        {
            if (key == static_cast<unsigned>(input::key::enter))
            {
                commit_field();
            }
            else if (key == static_cast<unsigned>(input::key::escape))
            {
                editing_.clear();
            }
            else if (key == static_cast<unsigned>(input::key::backspace))
            {
                text_.backspace();
            }
            else if (key == static_cast<unsigned>(input::key::erase))
            {
                text_.erase();
            }
            else if (control_held_ && key == 'A')
            {
                text_.select_all();
            }
            else if (key == static_cast<unsigned>(input::key::left))
            {
                text_.move(input::text_motion::left);
            }
            else if (key == static_cast<unsigned>(input::key::right))
            {
                text_.move(input::text_motion::right);
            }
            else if (key == static_cast<unsigned>(input::key::home))
            {
                text_.move(input::text_motion::start);
            }
            else if (key == static_cast<unsigned>(input::key::end))
            {
                text_.move(input::text_motion::end);
            }
            else if (key == static_cast<unsigned>(input::key::up) ||
                     key == static_cast<unsigned>(input::key::down))
            {
                if (editing_ != "asset_search")
                {
                    step_field(key == static_cast<unsigned>(input::key::up) ? 1 : -1);
                }
            }
        }
        catch (const std::exception& error)
        {
            diagnostics_open_ = true;
            status_ = error.what();
            diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow", status_);
        }

        changed = true;
    }

    return changed;
}

/// @brief Consume pointer commands owned by the graph chrome before Atlas dispatch.
bool flow_panel::pointer_input(input::event& event, float scale, const std::function<void()>& flush,
                               bool& changed)
{
    const auto inside = [](input::input_value point, ui::layout_rect rect)
    {
        return point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y &&
               point.y < rect.y + rect.height;
    };
    event.position.x /= scale;
    event.position.y /= scale;
    if (event.kind == input::event_kind::pointer_motion)
    {
        event.value.x /= scale;
        event.value.y /= scale;
    }

    if (event.kind == input::event_kind::pointer_scroll && editing_.empty() && !context_at_ &&
        inside(event.position, graph_bounds_) && event.value.y != 0)
    {
        flush();
        canvas_.cancel_gesture();
        tool_.zoom_at(event.value.y < 0 ? 1.25 : 0.8,
                      {event.position.x - graph_bounds_.x, event.position.y - graph_bounds_.y});
        changed = true;
        return true;
    }

    if (event.kind == input::event_kind::control_changed &&
        event.control == input::pointer_control::secondary)
    {
        if (event.value.x == 0)
        {
            flush();
            canvas_.cancel_gesture();
            editing_.clear();
            context_at_.reset();
            if (inside(event.position, graph_bounds_))
            {
                context_at_ = editor_flow::point{event.position.x, event.position.y};
            }

            changed = true;
        }

        return true;
    }

    if (context_at_ && inside(event.position, context_bounds_))
    {
        return true;
    }

    if (event.kind == input::event_kind::control_changed &&
        event.control == input::pointer_control::primary && event.value.x > 0)
    {
        changed |= context_at_.has_value();
        context_at_.reset();
        if (inside(event.position, graph_bounds_))
        {
            editing_.clear();
        }
    }

    return false;
}

/// @brief Normalize physical coordinates once and route through persistent Atlas capture state.
bool flow_panel::input(std::span<const input::event> events, float scale)
{
    if (preview_visible_)
    {
        return false;
    }

    if (!visible)
    {
        return false;
    }

    bool changed = false;
    const auto flush = [&]
    {
        try
        {
            changed |= canvas_.process(bridge_.values(), extend_, pan_);
        }
        catch (const std::exception& error)
        {
            status_ = error.what();
            diagnostics_open_ = true;
            changed = true;
        }

        bridge_.clear();
    };
    bridge_.clear();
    for (auto event : events)
    {
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset)
        {
            flush();
            extend_ = pan_ = control_held_ = false;
            editing_.clear();
            context_at_.reset();
        }

        if (event.kind == input::event_kind::text_input && !editing_.empty())
        {
            changed |= text_.append(event.control);
            continue;
        }

        if (event.device.kind == input::device_kind::keyboard &&
            event.kind == input::event_kind::control_changed)
        {
            flush();
            changed |= key_input(event.control, event.value.x > 0);
        }

        if (event.device.kind == input::device_kind::pointer &&
            pointer_input(event, scale, flush, changed))
        {
            continue;
        }

        if (editing_.empty() || event.device.kind != input::device_kind::pointer)
        {
            if (bridge_.on_input(event) != input::input_status::ok)
            {
                bridge_.clear();
                status_ = "Flow input batch capacity exceeded";
                diagnostics_open_ = true;
                return true;
            }
        }
    }

    flush();
    return changed;
}

/// @brief Catch user-facing validation/storage failures without retiring either document.
bool flow_panel::execute(const control_action& action, document_session& ui)
{
    if (action.kind == control_kind::flow_toggle)
    {
        activate(!visible);
        return true;
    }

    if (action.kind != control_kind::flow)
    {
        return false;
    }

    try
    {
        const diagnostics::operation_scope scope{sinks_, {"editor.flow.command", "editor.flow"}};
        canvas_.cancel_gesture();
        if (action.target != "context-screen")
        {
            context_at_.reset();
        }

        status_.clear();
        if (!action.target.starts_with("field:"))
        {
            editing_.clear();
        }

        if (action.target.starts_with("field:"))
        {
            edit_field(action.target.substr(6));
        }
        else if (action.target.starts_with("apply:"))
        {
            const auto found = fields_.find(action.target.substr(6));
            if (found == fields_.end())
            {
                throw std::invalid_argument("Inspector command is no longer available");
            }

            found->second.second({});
        }
        else if (!preview_command(action.target) && !command(action.target, ui))
        {
            throw std::invalid_argument("Unknown Flow editor command");
        }
    }
    catch (const std::exception& error)
    {
        diagnostics_open_ = true;
        status_ = error.what();
        diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow", status_);
    }

    return true;
}

} // namespace atlas::editor
