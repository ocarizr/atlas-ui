/** @file @brief Designer session state and authoring command dispatch. */
#include "designer_authoring.hpp"
#include "designer_hierarchy.hpp"
#include "editor_text_field.hpp"
#include <algorithm>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Find a descriptor while borrowing the document.
auto find(const ui_content::document& document, std::string_view id)
{
    return std::ranges::find(document.elements, id, &ui_content::element::id);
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
        binding_property_.reset();
        binding_context_.clear();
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
    binding_property_.reset();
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
        status =
            session.move_rejection(moving_, target, designer_hierarchy::position(action.delta));
        if (status.empty() &&
            session.move_element(moving_, target, designer_hierarchy::position(action.delta)))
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
    if (binding_command(target, session, status) ||
        execute_library_command(target, session, status))
    {
        return;
    }

    if (target.starts_with("type:"))
    {
        const auto type = designer_hierarchy::builtin(target.substr(5));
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
        begin_field(session, target.substr(6), status);
    }
    else if (target == "search")
    {
        if (!admit_field(draft_.begin(search_), status))
        {
            return;
        }

        editing_ = "search";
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
} // namespace atlas::editor
