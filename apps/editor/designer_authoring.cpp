/** @file @brief Typed insertion, hierarchy controls, filtering and drop routing. */
#include "designer_authoring.hpp"
#include <algorithm>
#include <map>
#include <ranges>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Fallback chrome button color.
constexpr std::array<float, 4> background{0.14F, 0.21F, 0.30F, 1};
/// @brief Drag type for built-in element presets.
constexpr std::string_view builtin_payload = "atlas.editor.builtin";
/// @brief Drag type for stable authored element IDs.
constexpr std::string_view element_payload = "atlas.editor.element";

/// @brief Find a descriptor while borrowing the document.
auto find(const ui_content::document& document, std::string_view id)
{
    return std::ranges::find(document.elements, id, &ui_content::element::id);
}

/// @brief Create a control with an owner-local Designer command.
control& command(panel_plan& plan, ui::layout_rect bounds, std::string label, std::string target)
{
    return plan.controls.emplace_back(bounds, background, std::move(label),
                                      control_action{control_kind::designer, std::move(target)});
}

/// @brief Resolve the library label used in controls and payloads.
std::optional<element_type> builtin(std::string_view name)
{
    const auto found = std::ranges::find(element_type_names, name);
    if (found == element_type_names.end())
    {
        return std::nullopt;
    }

    return static_cast<element_type>(found - element_type_names.begin());
}

/// @brief Decode the placement recorded on a hierarchy target.
hierarchy_position position(float value)
{
    if (value < 0)
    {
        return hierarchy_position::before;
    }

    return value > 0 ? hierarchy_position::after : hierarchy_position::inside;
}

/// @brief Evaluate the candidate using the same rules as the command.
std::string drop_reason(const document_session& session, const control_action& action,
                        const ui::drag_payload& payload)
{
    if (payload.type() == builtin_payload)
    {
        return action.delta == 0 && builtin(payload.text())
                   ? session.insertion_rejection(action.target)
                   : "Choose a container row for a new element";
    }

    if (payload.type() == widget_payload)
    {
        return action.delta == 0 ? session.widget_rejection({assets::parse_id(payload.text()),
                                                             assets::asset_type::widget},
                                                            action.target)
                                 : "Choose a container row for a new widget";
    }

    return session.move_rejection(payload.text(), action.target, position(action.delta));
}

/// @brief Attach structural preflight to the window drag domain.
void configure_drop(control& target, const document_session& session)
{
    target.destination = ui::drop_target_options{
        {std::string{element_payload}, std::string{builtin_payload}, std::string{widget_payload}},
        ui::drag_operations::copy_move};
    target.accepts = [&session, action = target.action](const ui::drag_event& event)
    {
        return drop_reason(session, action, event.payload).empty();
    };
}

/// @brief Show a display name while retaining the ID in the command.
std::string row_label(const ui_content::element& node)
{
    const auto type = node.widget ? "Widget"
                      : std::holds_alternative<ui::leaf_layout>(node.panel) && node.texture
                          ? "Image"
                          : element_type_names.at(node.panel.index());
    return (node.name.empty() ? node.id : node.name) + " [" + type + "]";
}

/// @brief Fold ASCII case for stable matching of type and ID names.
std::string folded(std::string value)
{
    for (auto& ch : value)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            ch = static_cast<char>(ch + ('a' - 'A'));
        }
    }

    return value;
}

/// @brief Test a logical pointer against a dock rectangle.
bool contains(ui::layout_rect rect, input::input_value point)
{
    return point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.width &&
           point.y < rect.y + rect.height;
}

/// @brief One visible authoring row in display order.
struct hierarchy_row
{
    /// @brief Borrowed descriptor for this composition.
    const ui_content::element* node;
    /// @brief Nesting relative to the document root.
    std::size_t depth;
    /// @brief Whether an expansion toggle is meaningful.
    bool has_children;
};

/// @brief Traverse siblings in authored order and retain ancestors of search matches.
std::vector<hierarchy_row> hierarchy_rows(const ui_content::document& document,
                                          const std::set<std::string, std::less<>>& collapsed,
                                          std::string query)
{
    const auto& elements = document.elements;
    std::map<std::string_view, std::vector<const ui_content::element*>> children;
    for (const auto& element : elements)
    {
        children[element.parent].push_back(&element);
    }

    query = folded(std::move(query));
    std::set<std::string_view> matches;
    if (!query.empty())
    {
        for (const auto& element : elements | std::views::reverse)
        {
            if (matches.contains(element.id) ||
                folded(row_label(element)).find(query) != std::string::npos)
            {
                matches.insert(element.id);
                matches.insert(element.parent);
            }
        }
    }

    std::vector<hierarchy_row> visible;
    std::vector<std::pair<const ui_content::element*, std::size_t>> stack{{&elements.front(), 0}};
    while (!stack.empty())
    {
        const auto [element, depth] = stack.back();
        stack.pop_back();
        if (!query.empty() && !matches.contains(element->id))
        {
            continue;
        }

        const auto group = children.find(element->id);
        visible.emplace_back(element, depth, group != children.end());
        if (group != children.end() && (!query.empty() || !collapsed.contains(element->id)))
        {
            for (auto* child : group->second | std::views::reverse)
            {
                stack.emplace_back(child, depth + 1);
            }
        }
    }

    return visible;
}

/// @brief Change the selected element's authored input policy in one transaction.
bool toggle_interaction(document_session& session)
{
    return session.edit_element(session.selected(),
                                [](auto& node)
                                {
                                    if (node.interaction)
                                    {
                                        node.interaction.reset();
                                    }
                                    else
                                    {
                                        node.interaction.emplace();
                                    }
                                });
}
} // namespace

/// @brief Reset transient state when the document owner or selection changes.
void designer_authoring::observe(const document_session& session)
{
    if (owner_ != session.identity())
    {
        owner_ = session.identity();
        collapsed_.clear();
        seen_selection_.clear();
        search_.clear();
        offset_ = 0;
        moving_.clear();
        wrap_ = false;
        multi_select_ = false;
        selected_ids_.clear();
        section_ = "Layout";
        inspector_offset_ = 0;
        editing_.clear();
    }

    if (seen_selection_ != session.selected())
    {
        multi_select_ = false;
        selected_ids_.clear();
        expand_selection(session);
        seen_selection_ = session.selected();
    }
}

/// @brief Retire gestures and drafts when leaving the Designer.
void designer_authoring::leave()
{
    editing_.clear();
    moving_.clear();
    wrap_ = false;
    multi_select_ = false;
    selected_ids_.clear();
    control_ = shift_ = false;
}

/// @brief Clipboard stays on the owner thread alongside the temporary draft.
void designer_authoring::bind_clipboard(editor_clipboard clipboard)
{
    clipboard_ = std::move(clipboard);
}

/// @brief Reveal the selection by expanding its ancestors.
void designer_authoring::expand_selection(const document_session& session)
{
    const auto& document = session.document();
    for (auto node = find(document, session.selected()); !node->parent.empty();)
    {
        collapsed_.erase(node->parent);
        node = find(document, node->parent);
    }
}

/// @brief Arrange built-in choices as commands and drag sources.
void designer_authoring::append_library(panel_plan& plan, ui::layout_rect bounds,
                                        const document_session& session,
                                        std::span<const assets::asset_record> records)
{
    if (bounds.width < 132 || bounds.height < 60)
    {
        return;
    }

    const auto tab_width = (bounds.width - 20) / 2;
    auto& builtins = command(plan, {bounds.x + 8, bounds.y + 28, tab_width, 23},
                             "Built-in elements", "library-builtins");
    builtins.display_label = "Built-in";
    builtins.color_key = project_widgets_ ? "control" : "accent";
    auto& widgets = command(plan, {bounds.x + 12 + tab_width, bounds.y + 28, tab_width, 23},
                            "Project widgets", "library-widgets");
    widgets.display_label = "Widgets";
    widgets.color_key = project_widgets_ ? "accent" : "control";
    const ui::layout_rect choices{bounds.x, bounds.y + 54, bounds.width, bounds.height - 54};
    if (project_widgets_ && !wrap_)
    {
        append_widget_library(plan, choices, session, records);
        return;
    }

    const auto reason = wrap_ ? std::string{} : session.insertion_rejection(session.selected());
    const auto width = tab_width;
    const auto all_rows = element_type_names.size() / 2;
    const auto visible = static_cast<std::size_t>(std::max(0.F, choices.height / 27.F));
    if (visible == 0)
    {
        return;
    }

    const auto rows = visible >= all_rows ? all_rows : std::max(std::size_t{1}, visible - 1);
    builtin_page_ %= (all_rows - 1) / rows + 1;
    const auto first = builtin_page_ * rows * 2;
    const auto end = std::min(element_type_names.size(), first + rows * 2);
    for (auto i = first; i < end; ++i)
    {
        const auto row = (i - first) / 2;
        const auto y = choices.y + static_cast<float>(row) * 27;

        const auto type = std::string{element_type_names[i]};
        auto& item =
            command(plan, {bounds.x + 8 + static_cast<float>(i % 2) * (width + 4), y, width, 24},
                    (wrap_ ? "Wrap with " : "Add ") + type, "type:" + type);
        item.help = reason;
        item.display_label = element_type_names[i];
        item.enabled = !wrap_ || i != static_cast<std::size_t>(element_type::visual);
        if (!wrap_)
        {
            item.source = ui::drag_source_options{ui::drag_payload::text(builtin_payload, type),
                                                  ui::drag_operations::copy};
        }
    }

    if (rows < all_rows && visible > 1)
    {
        const auto y = choices.y + static_cast<float>(rows) * 27;
        command(plan, {bounds.x + 8, y, width, 23}, "More built-in types", "builtin-next")
            .display_label = "More types";
    }
}

/// @brief Present the current window onto the expanded or filtered hierarchy.
void designer_authoring::append_hierarchy(panel_plan& plan, ui::layout_rect bounds,
                                          const document_session& session)
{
    if (bounds.width < 132 || bounds.height < 84)
    {
        return;
    }

    auto& search = command(plan, {bounds.x + 8, bounds.y + 28, bounds.width - 16, 24},
                           "Search hierarchy", "search");
    search.label += editing_ == "search" ? " | " + draft_label()
                    : search_.empty()    ? ""
                                         : " | " + search_;
    const auto visible = hierarchy_rows(session.document(), collapsed_, search_);

    rows_ = static_cast<std::size_t>(std::max(1.F, (bounds.height - 80) / 26));
    offset_ = std::min(offset_, visible.size() - std::min(rows_, visible.size()));
    for (std::size_t i = offset_; i < std::min(visible.size(), offset_ + rows_); ++i)
    {
        const auto [node, depth, has_children] = visible[i];
        const auto y = bounds.y + 54 + static_cast<float>(i - offset_) * 26;
        const auto x = bounds.x + 8 + static_cast<float>(std::min(depth, std::size_t{5})) * 8;
        const auto width = bounds.x + bounds.width - 8 - x;
        if (has_children)
        {
            const bool closed = collapsed_.contains(node->id);
            auto& toggle =
                command(plan, {x, y + 1, 21, 22}, (closed ? "Expand " : "Collapse ") + node->id,
                        "toggle:" + node->id);
            toggle.display_label = closed ? "+" : "-";
        }

        auto& entry = plan.controls.emplace_back(ui::layout_rect{x + 24, y + 2, width - 44, 21},
                                                 background, row_label(*node),
                                                 control_action{control_kind::select, node->id});
        entry.color_key = node->id == session.selected() ||
                                  std::ranges::find(selected_ids_, node->id) != selected_ids_.end()
                              ? "accent"
                              : "control";
        configure_drop(entry, session);
        if (!node->parent.empty())
        {
            entry.source = ui::drag_source_options{
                ui::drag_payload::text(element_payload, node->id), ui::drag_operations::move};
            for (const auto direction : {-1.F, 1.F})
            {
                auto& target = plan.controls.emplace_back(
                    ui::layout_rect{x + width - 19, y + (direction > 0 ? 13.F : 1.F), 19, 11},
                    background, (direction < 0 ? "Move before " : "Move after ") + node->id,
                    control_action{control_kind::designer_drop, node->id, direction});
                target.display_label = direction < 0 ? "^" : "v";
                configure_drop(target, session);
            }
        }
    }

    const auto footer = bounds.y + bounds.height - 25;
    const auto width = (bounds.width - 24) / 4;
    command(plan, {bounds.x + 8, footer, width, 23}, "Scroll hierarchy up", "up").display_label =
        "Up";
    command(plan, {bounds.x + 10 + width, footer, width, 23}, "Scroll hierarchy down", "down")
        .display_label = "Down";
    command(plan, {bounds.x + 12 + width * 2, footer, width, 23},
            moving_.empty() ? "Move selection" : "Cancel move", "move")
        .display_label = moving_.empty() ? "Move" : "Cancel";
    command(plan, {bounds.x + 14 + width * 3, footer, width, 23},
            multi_select_ ? "End multi-select" : "Multi-select", "multi")
        .display_label = multi_select_ ? "Done" : "Multi";
}

/// @brief Resolve keyboard and pointer commands from the same controls.
bool designer_authoring::execute(const control_action& action, document_session& session,
                                 std::string& status)
{
    const std::string_view target = action.target;
    if (action.kind == control_kind::select && !moving_.empty())
    {
        status = session.move_rejection(moving_, target, hierarchy_position::inside);
        if (status.empty() && session.reparent(moving_, target))
        {
            moving_.clear();
        }

        return true;
    }

    if (action.kind == control_kind::designer_drop && !moving_.empty())
    {
        status = session.move_rejection(moving_, target, position(action.delta));
        if (status.empty() && session.move_element(moving_, target, position(action.delta)))
        {
            moving_.clear();
        }

        return true;
    }

    if (action.kind == control_kind::designer_drop)
    {
        status = "Choose Move selection to move an element";
        return true;
    }

    if (action.kind == control_kind::select && multi_select_)
    {
        if (target != session.selected())
        {
            if (!std::erase(selected_ids_, action.target))
            {
                selected_ids_.push_back(action.target);
            }
        }

        return true;
    }

    if (action.kind != control_kind::designer)
    {
        return false;
    }

    execute_command(target, session, status);
    return true;
}

/// @brief Apply one Designer intent outside the input tree callbacks.
void designer_authoring::execute_command(std::string_view target, document_session& session,
                                         std::string& status)
{
    if (execute_library_command(target, session, status))
    {
        return;
    }

    if (target.starts_with("type:"))
    {
        const auto type = builtin(target.substr(5));
        status = wrap_ ? "" : session.insertion_rejection(session.selected());
        if (type && status.empty())
        {
            const auto changed = wrap_ ? session.wrap_element(session.selected(), *type)
                                       : session.insert_element(*type, session.selected());
            status = changed ? "" : "The element could not be placed";
            wrap_ &= !changed;
        }
    }
    else if (target.starts_with("toggle:"))
    {
        const std::string id{target.substr(7)};
        if (!collapsed_.erase(id))
        {
            collapsed_.insert(id);
        }
    }
    else if (target.starts_with("section:"))
    {
        section_ = target.substr(8);
        inspector_offset_ = 0;
    }
    else if (target.starts_with("field:"))
    {
        begin_field(session, target.substr(6));
    }
    else if (target == "search")
    {
        editing_ = "search";
        draft_.begin(search_);
        draft_.select_all();
    }
    else if (target == "up" || target == "down")
    {
        offset_ = target == "up" ? offset_ - std::min(offset_, rows_) : offset_ + rows_;
    }
    else if (target == "more")
    {
        ++inspector_offset_;
    }
    else if (target == "less")
    {
        inspector_offset_ -= std::min(inspector_offset_, std::size_t{1});
    }
    else if (target == "move")
    {
        moving_ = moving_.empty() ? std::string{session.selected()} : "";
        status = moving_.empty() ? "" : "Choose a parent or a before/after target";
    }
    else if (target == "multi")
    {
        multi_select_ = !multi_select_;
        selected_ids_.clear();
        moving_.clear();
    }
    else if (target == "wrap")
    {
        wrap_ = !wrap_;
        status = wrap_ ? "Choose a container in Element Library" : "";
    }
    else if (target == "duplicate")
    {
        status = session.duplicate_element(session.selected())
                     ? ""
                     : "This element cannot be duplicated";
    }
    else if (target == "normalize")
    {
        status = session.normalize_overlay_layers(session.selected())
                     ? ""
                     : "No Overlay layers to migrate";
    }
    else if (target == "interaction")
    {
        status = toggle_interaction(session)
                     ? ""
                     : "Current document behavior requires this input configuration";
    }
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

    if (request.payload.type() == builtin_payload)
    {
        const auto type = builtin(request.payload.text());
        return type && session.insert_element(*type, target.target);
    }

    if (request.payload.type() == widget_payload)
    {
        return place_widget({assets::parse_id(request.payload.text()), assets::asset_type::widget},
                            target.target, session, status);
    }

    return session.move_element(request.payload.text(), target.target, position(target.delta));
}

/// @brief Reuse the exact structural policy for the on-screen pointer hint.
std::string designer_authoring::describe_drop(const control_action& target,
                                              const ui::drag_payload& payload,
                                              const document_session& session) const
{
    if (payload.type() != builtin_payload && payload.type() != element_payload &&
        payload.type() != widget_payload)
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

/// @brief Show the active caret or both ends of the selected range using the text shaper.
std::string designer_authoring::draft_label() const
{
    const auto selected = draft_.selection();
    auto label = std::string{draft_.value()};
    if (selected.empty())
    {
        label.insert(draft_.caret(), "\u258f");
    }
    else
    {
        const auto first = static_cast<std::size_t>(selected.data() - draft_.value().data());
        label.insert(first + selected.size(), "\u27e7");
        label.insert(first, "\u27e6");
    }

    return label;
}

/// @brief Clipboard failures preserve both the draft and its current selection.
bool designer_authoring::edit_key(input::key key, std::string& status)
{
    if (control_ && key == input::key::a)
    {
        draft_.select_all();
        return true;
    }

    if (control_ && (key == input::key::c || key == input::key::x))
    {
        const auto selected = draft_.selection();
        if (selected.empty())
        {
            return false;
        }

        if (!clipboard_.write || !clipboard_.write(selected))
        {
            status = "Clipboard is unavailable";
        }
        else if (key == input::key::x)
        {
            draft_.erase();
        }

        return true;
    }

    if (control_ && key == input::key::v)
    {
        const auto text = clipboard_.read ? clipboard_.read() : std::nullopt;
        status = text && draft_.replace_selection(*text)
                     ? ""
                     : "Paste requires single-line text within the field limit";
        return true;
    }

    switch (key)
    {
        case input::key::left:
            draft_.move(input::text_motion::left, shift_);
            break;
        case input::key::right:
            draft_.move(input::text_motion::right, shift_);
            break;
        case input::key::home:
            draft_.move(input::text_motion::start, shift_);
            break;
        case input::key::end:
            draft_.move(input::text_motion::end, shift_);
            break;
        case input::key::backspace:
            draft_.backspace();
            break;
        case input::key::erase:
            draft_.erase();
            break;
        default:
            return false;
    }

    return true;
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
                changed |= edit_key(key, status);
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
