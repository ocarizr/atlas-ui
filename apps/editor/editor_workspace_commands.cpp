/** @file @brief Workspace transitions and explicit command-owner routing. */
#include "editor_view_state.hpp"
#include "project_commands.hpp"
#include <algorithm>
#include <charconv>

namespace atlas::editor
{
namespace
{
/// @brief Reject partial IDs, signed values and overflow before command dispatch.
std::uint64_t index_from(std::string_view value)
{
    std::uint64_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
    {
        throw std::invalid_argument("Invalid workspace command target");
    }

    return result;
}

/// @brief Apply keyboard increments or normalize a pointer gesture to a split proportion.
void resize_dock(dock_preferences& layout, std::size_t dock, std::string_view command, float delta,
                 const workspace_regions& geometry)
{
    auto& fraction = layout.fractions.at(dock);
    float change = command == "narrow" ? -0.05F : 0.05F;
    if (command == "drag")
    {
        const std::array extents{geometry.surface.width, geometry.surface.width,
                                 geometry.surface.height, geometry.preview.height,
                                 geometry.surface.width};
        const auto direction = dock == 1 || dock == 2 ? -1.F : 1.F;
        change = direction * delta / std::max(1.F, extents.at(dock));
    }

    fraction = std::clamp(fraction + change, 0.10F, 0.75F);
}
} // namespace

/// @brief Workspace-only operations require the shell to be enabled.
workspace_preferences& editor_view::impl::active_workspace_preferences()
{
    if (!workspace_shell)
    {
        throw std::logic_error("Workspace shell is unavailable");
    }

    return *workspace_shell;
}

/// @brief Preference writes are transactional and never touch an authored document owner.
void editor_view::impl::change_workspace(workspace_preferences next)
{
    auto& current = active_workspace_preferences();
    next.restore_ribbon_context();
    if (current == next)
    {
        return;
    }

    if (persist_workspace)
    {
        persist_workspace(write_workspace_preferences(next));
    }

    if (current.active != next.active)
    {
        if (current.active == workspace_mode::accessibility)
        {
            semantic_workspace.clear();
            workspace_accessibility_fields = {};
            preview_press.reset();
        }

        const auto previous = static_cast<std::size_t>(current.active);
        const auto following = static_cast<std::size_t>(next.active);
        const auto focused = chrome ? chrome->focused_action() : std::nullopt;
        if (focused && (focused->kind != control_kind::workspace_shell ||
                        !focused->target.starts_with("mode:")))
        {
            workspace_focus[previous] = focused;
        }

        restored_focus = workspace_focus[following].value_or(
            control_action{control_kind::workspace_shell, "mode:" + std::to_string(following)});
    }

    current = std::move(next);
}

/// @brief Snapshot the source selection before a mode or document transition.
void editor_view::impl::remember_workspace_selection()
{
    if (workspace && workspace->size() == 0)
    {
        return;
    }

    const auto mode = active_workspace_preferences().active;
    auto& bookmark = workspace_bookmarks[static_cast<std::size_t>(mode)];
    if (mode == workspace_mode::designer || mode == workspace_mode::accessibility)
    {
        workspace_selections[{workspace ? workspace->active_id() : 0, mode}] = session().selected();
        bookmark.element = session().selected();
    }

    if (mode != workspace_mode::flow && workspace && workspace->active_id() != 0)
    {
        const auto utf8 = path().u8string();
        bookmark.source.assign(utf8.begin(), utf8.end());
    }
}

/// @brief Resolve stable document and element identities only within already-opened tabs.
void editor_view::impl::restore_workspace_bookmarks()
{
    const auto mode = active_workspace_preferences().active;
    for (std::size_t index = 0; index < workspace_bookmarks.size(); ++index)
    {
        const auto& bookmark = workspace_bookmarks[index];
        const auto destination = static_cast<workspace_mode>(index);
        if (workspace && !bookmark.source.empty() && destination != workspace_mode::flow)
        {
            const std::u8string utf8{bookmark.source.begin(), bookmark.source.end()};
            if (const auto id = workspace->open_id(std::filesystem::path{utf8}))
            {
                if (!bookmark.element.empty() && (destination == workspace_mode::designer ||
                                                  destination == workspace_mode::accessibility))
                {
                    workspace_selections[{*id, destination}] = bookmark.element;
                }

                if (mode == destination)
                {
                    workspace->activate(*id);
                }
            }
        }
    }

    if (!workspace || workspace->size() > 0)
    {
        restore_workspace_selection(false);
    }
}

/// @brief Checkpoint after document recovery succeeds, with no history or preview changes.
void editor_view::impl::checkpoint_workspace_selection()
{
    if (workspace_shell && persist_workspace && (!workspace || workspace->size() > 0))
    {
        remember_workspace_selection();
        auto next = active_workspace_preferences();
        next.bookmarks = workspace_bookmarks;
        change_workspace(std::move(next));
    }
}

/// @brief Restore the target workspace's selection only if the draft still contains it.
void editor_view::impl::restore_workspace_selection(bool document_changed)
{
    if (workspace && document_changed)
    {
        const auto open = workspace->tabs();
        std::erase_if(workspace_selections,
                      [&](const auto& entry)
                      {
                          return std::ranges::find(open, entry.first.first, &document_tab::id) ==
                                 open.end();
                      });
    }

    const auto id = workspace ? workspace->active_id() : 0;
    const auto found = workspace_selections.find({id, active_workspace_preferences().active});
    if (found != workspace_selections.end() &&
        std::ranges::find(session().document().elements, found->second, &ui_content::element::id) !=
            session().document().elements.end())
    {
        session().select(found->second);
    }
}

/// @brief Each action's encoded owner is checked again before touching its history.
bool editor_view::impl::execute_workspace_shell(const control_action& action)
{
    if (project_modal() &&
        (action.kind != control_kind::workspace_shell ||
         (!action.target.starts_with("prompt-") && !action.target.starts_with("settings-"))))
    {
        return true;
    }

    const auto& state = active_workspace_preferences();
    const auto index = static_cast<std::size_t>(state.active);
    const bool viewing_flow = state.active == workspace_mode::flow && flow;
    switch (action.kind)
    {
        case control_kind::save:
        case control_kind::undo:
        case control_kind::redo:
            if (viewing_flow && action.target == "flow")
            {
                const auto command = action.kind == control_kind::save   ? "save"
                                     : action.kind == control_kind::undo ? "undo"
                                                                         : "redo";
                return flow->execute({control_kind::flow, command}, session());
            }

            if (viewing_flow ||
                index_from(action.target) != (workspace ? workspace->active_id() : 0))
            {
                throw std::invalid_argument("The document history target is no longer active");
            }

            return false;
        case control_kind::document_tab:
            if (!workspace)
            {
                throw std::logic_error("Document tab requires an open workspace");
            }

            {
                const auto id = index_from(action.target);
                const auto documents = workspace->tabs();
                if (std::ranges::find(documents, id, &document_tab::id) == documents.end())
                {
                    throw std::invalid_argument("The tab's document is no longer open");
                }

                if (viewing_flow)
                {
                    auto next = state;
                    next.active = workspace_mode::designer;
                    change_workspace(next);
                    restored_focus = action;
                }

                workspace->activate(id);
            }
            return true;
        case control_kind::previous:
            if (workspace_pages[index] > 0)
            {
                --workspace_pages[index];
            }

            return true;
        case control_kind::next:
            ++workspace_pages[index];
            return true;
        case control_kind::assets_search:
            return true;
        case control_kind::accessibility:
            if (state.active == workspace_mode::accessibility)
            {
                return workspace_accessibility_fields.execute(action.target, session());
            }

            return false;
        case control_kind::accessibility_workspace:
            return state.active == workspace_mode::accessibility &&
                   execute_accessibility_workspace(action);
        case control_kind::unavailable:
            throw std::invalid_argument("The command's capability owner is unavailable");
        case control_kind::workspace_shell:
            execute_ribbon_command(action);
            return true;
        default:
            return false;
    }
}

/// @brief Apply a semantic command and reveal its staged field when the chrome is rebuilt.
bool editor_view::impl::execute_accessibility_workspace(const control_action& action)
{
    if (!semantic_workspace.execute(action.target, session(), sinks))
    {
        return false;
    }

    if (auto target = semantic_workspace.take_focus())
    {
        if (target->kind == control_kind::accessibility && target->target.starts_with("field:"))
        {
            workspace_accessibility_fields.reveal(target->target.substr(6));
        }

        restored_focus = std::move(target);
    }

    return true;
}

/// @brief Route project actions to the prompt or to the active project owner.
void editor_view::impl::execute_project_ribbon_command(std::string_view target)
{
    if (target == "project-new" || target.starts_with("prompt-"))
    {
        project_prompt_command(target);
        return;
    }

    if (target == "project-settings" || target.starts_with("settings-"))
    {
        project_settings_command(target);
        return;
    }

    if (target == "project-cook" || target == "project-package" || target == "project-incremental")
    {
        project_build_command(target);
        return;
    }

    if (target == "project-save" && projects.save)
    {
        if (save_project())
        {
            status = "Project saved.";
        }

        return;
    }

    if (target != "project-open" || !projects.open)
    {
        throw std::logic_error("Project command is unavailable");
    }

    projects.open();
}

/// @brief Apply presentation-only commands without touching document history.
void editor_view::impl::execute_ribbon_command(const control_action& action)
{
    const std::string_view target = action.target;
    if (target == "document-open" && workspace)
    {
        if (const auto document = choose_widget_document(path().parent_path()))
        {
            (void)workspace->open(*document);
            auto next = active_workspace_preferences();
            next.active = workspace_mode::designer;
            change_workspace(std::move(next));
        }

        return;
    }

    if (target == "project-new" || target == "project-open" || target == "project-save" ||
        target == "project-settings" || target == "project-cook" || target == "project-package" ||
        target == "project-incremental" || target.starts_with("prompt-") ||
        target.starts_with("settings-"))
    {
        execute_project_ribbon_command(target);
        return;
    }

    if (target.starts_with("layout-"))
    {
        execute_layout_command(target);
        return;
    }

    const auto separator = target.find(':');
    const auto operation = target.substr(0, separator);
    if (operation == "tabs-previous" || operation == "tabs-next")
    {
        document_page = operation == "tabs-next"
                            ? document_page + 1
                            : document_page - std::min(document_page, std::size_t{1});
        return;
    }

    if (operation == "dock-sizing")
    {
        dock_sizing_open = !dock_sizing_open;
        return;
    }

    auto next = active_workspace_preferences();
    auto& docks = next.docks[static_cast<std::size_t>(next.active)];
    if (operation == "reset")
    {
        docks = {};
    }
    else if (operation == "ribbon-collapse")
    {
        next.ribbon_collapsed = !next.ribbon_collapsed;
    }
    else if (separator != std::string_view::npos)
    {
        const auto value = index_from(target.substr(separator + 1));
        if (operation == "mode" && value < workspace_names.size() &&
            (value != static_cast<std::size_t>(workspace_mode::flow) || flow))
        {
            next.active = static_cast<workspace_mode>(value);
        }
        else if (operation == "ribbon" && value < ribbon_names.size() &&
                 next.ribbon_available(static_cast<std::size_t>(value)))
        {
            next.ribbon = static_cast<std::size_t>(value);
            next.ribbon_collapsed = false;
        }
        else if (operation == "toggle" && value <= dock_names.size())
        {
            docks.toggle(static_cast<workspace_dock>(value));
        }
        else if ((operation == "drag" || operation == "narrow" || operation == "widen") &&
                 value < dock_names.size())
        {
            resize_dock(docks, static_cast<std::size_t>(value), operation, action.delta,
                        workspace_geometry);
        }
        else
        {
            throw std::invalid_argument("Invalid workspace command target");
        }
    }
    else
    {
        throw std::invalid_argument("Unknown workspace command");
    }

    change_workspace(std::move(next));
    if (operation == "mode")
    {
        restore_workspace_bookmarks();
    }
}

/// @brief Install the commands for this window's project context.
void editor_view::bind_project_actions(project_actions actions)
{
    impl_->projects = std::move(actions);
    impl_->chrome.reset();
}

/// @brief Enable the prototype with a complete, validated preference candidate.
void editor_view::enable_workspace_shell(std::string_view preferences,
                                         std::function<void(std::string_view)> persist)
{
    auto next =
        preferences.empty() ? workspace_preferences{} : parse_workspace_preferences(preferences);
    next.restore_ribbon_context();
    impl_->workspace_bookmarks = next.bookmarks;
    impl_->workspace_selections.clear();
    impl_->layout_popup = layout_menu::closed;
    impl_->workspace_shell = std::move(next);
    impl_->persist_workspace = std::move(persist);
    impl_->restore_workspace_bookmarks();
    impl_->chrome.reset();
}
} // namespace atlas::editor
