/** @file @brief Runtime semantic capture and read-only navigation diagnostics. */
#include "accessibility_workspace.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <charconv>

namespace atlas::editor
{
namespace
{
/// @brief Use the runtime role vocabulary for name checks.
using role = accessibility::role;

/// @brief Keep the runtime session and generation when converting a semantic identity.
ui::element_handle handle(accessibility::identity id)
{
    return {id.index, id.generation, id.session};
}

/// @brief Exclude passive grouping roles unless they can receive focus.
bool name_required(const accessibility::node& node)
{
    return node.focusable || (node.kind != role::group && node.kind != role::tab_group &&
                              node.kind != role::list && node.kind != role::scroll_container);
}

/// @brief Treat empty or whitespace-only authored text as lacking a value.
bool blank(std::string_view value)
{
    return value.find_first_not_of(" \r\n\t") == std::string_view::npos;
}
} // namespace

/// @brief Invalidate observations on both authored revisions and preview replacement.
bool accessibility_workspace::observe(document_session& document)
{
    const auto root = document.preview_element(document.document().elements.front().id);
    if (owner_ == document.identity() && revision_ == document.revision_id() &&
        preview_root_ == root)
    {
        return false;
    }

    clear();
    owner_ = document.identity();
    revision_ = document.revision_id();
    preview_root_ = root;
    return true;
}

/// @brief Keep the overlay preference while retiring document-owned observations.
void accessibility_workspace::clear() noexcept
{
    const auto overlays = overlay_;
    *this = accessibility_workspace{};
    overlay_ = overlays;
}

/// @brief Report which owner receives focus navigation.
bool accessibility_workspace::walking() const noexcept
{
    return walking_;
}

/// @brief Report whether the selected semantics are shown as staged fields.
bool accessibility_workspace::editing() const noexcept
{
    return editing_;
}

/// @brief Transfer the requested focus target to the rebuilt chrome.
std::optional<control_action> accessibility_workspace::take_focus()
{
    return std::exchange(focus_, std::nullopt);
}

/// @brief Discard pending navigation and recorded focus before returning to editing.
void accessibility_workspace::end_walkthrough() noexcept
{
    walking_ = false;
    focused_ = {};
    path_.clear();
    packets_.clear();
}

/// @brief Append a distinct transition to the bounded visible history.
void accessibility_workspace::record_focus(ui::element_handle focused)
{
    if (focused == focused_)
    {
        return;
    }

    focused_ = focused;
    if (path_.size() == 12)
    {
        path_.erase(path_.begin());
    }

    auto id = widget_->authored_id(focused);
    path_.push_back(id.empty() ? (focused.generation ? "Generated entry" : "No focus")
                               : std::move(id));
}

/// @brief Route queued packets and record focus after each one.
bool accessibility_workspace::replay(ui::input_session& input)
{
    record_focus(input.focused());
    for (const auto& packet : packets_)
    {
        if (!input.process_more({&packet, 1}))
        {
            return false;
        }

        record_focus(input.focused());
    }

    packets_.clear();
    return true;
}

/// @brief Probe keyboard reachability or replay the user's private walkthrough.
bool accessibility_workspace::inspect_navigation(ui::input_session& input,
                                                 document_session& document)
{
    if (walking_)
    {
        return replay(input);
    }

    constexpr ui::input_event release_shift{.kind = ui::input_kind::key_up,
                                            .key = static_cast<unsigned>(input::key::shift)};
    if (!input.process_more({&release_shift, 1}) || !input.focus({}))
    {
        return false;
    }

    const auto& source = document.document();
    has_tab_entry_ = source.focus_input && source.focus_input->keyboard &&
                     input.navigate(ui::focus_direction::next);
    if (!input.focus({}))
    {
        return false;
    }

    unreachable_.clear();
    for (const auto& element : source.elements)
    {
        if (!element.focus || !input.can_focus(document.preview_element(element.id).generation
                                                   ? widget_->find(element.id)
                                                   : ui::element_handle{}))
        {
            continue;
        }

        if (std::ranges::any_of(element.focus->destinations,
                                [&](const auto& destination)
                                {
                                    return !destination.empty() &&
                                           !input.can_focus(widget_->find(destination));
                                }))
        {
            unreachable_.push_back(element.id);
        }
    }

    return true;
}

/// @brief Capture runtime semantics and measure supported navigation in a private widget.
bool accessibility_workspace::capture(
    document_session& document, ui::layout_engine& layout, ui::layout_rect viewport,
    const std::function<std::optional<localization::resolved_text>(std::string_view)>& resolve)
{
    observe(document);
    if (!widget_)
    {
        widget_ = document.make_preview(document.document(), {}, {}, {}, true);
    }

    if (!widget_)
    {
        return false;
    }

    auto& tree = widget_->tree();
    auto geometry = layout.update(tree, viewport);
    if (geometry.status() && widget_->measure_generated(geometry))
    {
        geometry = layout.update(tree, viewport);
    }

    auto& input = widget_->input();
    if (!geometry.status() || !input.begin_frame(++frame_, tree.snapshot(), geometry) ||
        !input.process({}) || !inspect_navigation(input, document))
    {
        return false;
    }

    semantics_.clear();
    locales_.clear();
    for (auto& node : input.accessibility_nodes({},
                                                [&](std::string_view key)
                                                {
                                                    auto text = resolve(key);
                                                    if (!text)
                                                    {
                                                        return std::string{};
                                                    }

                                                    locales_.emplace(key, text->locale);
                                                    return std::move(text->text);
                                                }))
    {
        auto target = handle(node.id);
        auto owner = widget_->authored_id(target);
        const auto& elements = document.document().elements;
        while (std::ranges::find(elements, owner, &ui_content::element::id) == elements.end())
        {
            target = tree.parent(target);
            if (!target.generation)
            {
                owner = elements.front().id;
                break;
            }

            owner = widget_->authored_id(target);
        }

        const auto parent = std::ranges::find(semantics_, node.parent,
                                              [](const auto& row)
                                              {
                                                  return row.node.id;
                                              });
        const auto depth = parent == semantics_.end() ? 0 : parent->depth + 1;
        semantics_.push_back({std::move(node), std::move(owner), depth});
    }

    return input.tick() && input.late_tick() && input.end_frame() &&
           tree.apply(tree.commands().seal());
}

/// @brief Build actionable findings from the current private widget observation.
void accessibility_workspace::check(const document_session& document,
                                    const diagnostics::services& diagnostics)
{
    diagnostics::operation_measurement operation{diagnostics,
                                                 {"editor.accessibility.checks", "editor"}};
    findings_.clear();
    selected_finding_.reset();
    findings_offset_ = 0;
    checked_ = true;
    bool focusable = false;
    for (const auto& row : semantics_)
    {
        const auto& node = row.node;
        focusable |= node.enabled && node.focusable;
        const auto authored =
            std::ranges::find(document.document().elements, row.element, &ui_content::element::id);
        const auto* descriptor = authored->accessible ? &*authored->accessible : nullptr;
        if (name_required(node) && blank(node.name))
        {
            findings_.push_back({row.element, "Missing accessible name",
                                 "Set an accessible name or resolve its name key in the Inspector.",
                                 "name"});
        }

        if (descriptor && !descriptor->name_key.empty() && blank(node.name))
        {
            findings_.push_back(
                {row.element, "Unresolved name key",
                 "Add a translation for " + descriptor->name_key + " or choose a valid name key.",
                 "name-key"});
        }

        if (descriptor && !descriptor->description_key.empty() && blank(node.description))
        {
            findings_.push_back({row.element, "Unresolved description key",
                                 "Add a translation for " + descriptor->description_key +
                                     " or choose a valid description key.",
                                 "description-key"});
        }
    }

    const auto& source = document.document();
    if (!has_tab_entry_ &&
        (focusable || std::ranges::any_of(source.elements,
                                          [](const auto& element)
                                          {
                                              return element.interaction &&
                                                     element.interaction->focusable;
                                          })))
    {
        findings_.push_back(
            {source.elements.front().id, "No keyboard Tab entry",
             "Enable keyboard navigation and include a visible, enabled Tab stop."});
    }

    for (const auto& element : unreachable_)
    {
        findings_.push_back({element, "Unavailable focus destination",
                             "Choose a visible, enabled, focusable destination for the link."});
    }
}

/// @brief Resolve the current finding's authored owner and give its correction keyboard focus.
void accessibility_workspace::select_finding(std::string_view command, document_session& document)
{
    std::size_t index = 0;
    const auto result = std::from_chars(command.data(), command.data() + command.size(), index);
    if (result.ec != std::errc{} || result.ptr != command.data() + command.size() ||
        index >= findings_.size())
    {
        return;
    }

    selected_finding_ = index;
    const auto& finding = findings_[index];
    document.select(finding.element);
    if (!finding.field.empty())
    {
        editing_ = true;
        const auto& elements = document.document().elements;
        const auto authored =
            std::ranges::find(elements, finding.element, &ui_content::element::id);
        focus_ = control_action{control_kind::accessibility,
                                authored->accessible ? "field:" + finding.field : "mode"};
    }
}

/// @brief Accept a workspace intent while its document and preview are current.
bool accessibility_workspace::execute(std::string_view command, document_session& document,
                                      const diagnostics::services& diagnostics)
{
    if (observe(document))
    {
        return true;
    }

    if (command == "checks")
    {
        if (!walking_)
        {
            check(document, diagnostics);
            if (!findings_.empty())
            {
                focus_ = control_action{control_kind::accessibility_workspace, "finding:0"};
            }
        }
    }
    else if (command == "walkthrough")
    {
        if (walking_)
        {
            end_walkthrough();
        }
        else
        {
            walking_ = true;
        }
    }
    else if (command == "overlay")
    {
        overlay_ = !overlay_;
    }
    else if (command == "overview" || command == "edit")
    {
        editing_ = command == "edit";
    }
    else if (command.starts_with("select:"))
    {
        document.select(command.substr(7));
    }
    else if (command.starts_with("finding:"))
    {
        select_finding(command.substr(8), document);
    }
    else if (command.starts_with("replay:") && walking_)
    {
        command.remove_prefix(7);
        input::action_id id = 0;
        const auto result = std::from_chars(command.data(), command.data() + command.size(), id);
        if (result.ec == std::errc{} && result.ptr == command.data() + command.size() && id)
        {
            packets_.push_back(
                {.kind = ui::input_kind::action,
                 .action = input::action_event{.action = id,
                                               .phase = input::action_phase::performed,
                                               .value = {1, 0},
                                               .frame = frame_ + 1}});
        }
    }
    else if (command == "tree-previous" || command == "tree-next")
    {
        if (command == "tree-next")
        {
            ++tree_offset_;
        }
        else if (tree_offset_ > 0)
        {
            --tree_offset_;
        }
    }
    else if (command == "finding-previous" || command == "finding-next")
    {
        if (command == "finding-next")
        {
            ++findings_offset_;
        }
        else if (findings_offset_ > 0)
        {
            --findings_offset_;
        }
    }

    return true;
}

/// @brief Capture navigation without delivering activation keys to the widget.
bool accessibility_workspace::route(std::span<const input::event> events,
                                    std::vector<input::event>& forwarded)
{
    if (!walking_ || events.empty())
    {
        return false;
    }

    bool changed = false;
    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset)
        {
            end_walkthrough();
            changed = true;
        }

        if (!walking_ || event.kind != input::event_kind::control_changed ||
            event.device.kind != input::device_kind::keyboard)
        {
            forwarded.push_back(event);
            continue;
        }

        const auto key = static_cast<input::key>(event.control);
        if (key == input::key::escape)
        {
            end_walkthrough();
        }
        else if (key == input::key::tab || key == input::key::shift || key == input::key::left ||
                 key == input::key::right || key == input::key::up || key == input::key::down)
        {
            packets_.push_back(
                {.kind = event.value.x == 0 ? ui::input_kind::key_up : ui::input_kind::key_down,
                 .key = event.control});
        }

        changed = true;
    }

    return changed;
}
} // namespace atlas::editor
