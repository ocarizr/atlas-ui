/** @file @brief Theme publication retains preview state and chrome focus identities. */
#include "color_inspector.hpp"
#include "editor_view_state.hpp"

namespace atlas::editor
{
/// @brief Dedicated inspectors own their commands and are mutually exclusive.
bool editor_view::impl::execute_inspector(const control_action& action)
{
    switch (action.kind)
    {
        case control_kind::project_palette:
            if (project_palettes)
            {
                theme_fields.visible = accessibility_fields.visible = false;
                project_palettes->execute(action.target);
            }
            break;
        case control_kind::color_source:
            cycle_color_source(session(), action.target == "material");
            break;
        case control_kind::theme:
            if (project_palettes)
            {
                project_palettes->visible = false;
            }
            theme_fields.execute(action.target, theme);
            if (theme_fields.visible)
            {
                accessibility_fields.visible = false;
            }
            break;
        case control_kind::accessibility:
            if (project_palettes)
            {
                project_palettes->visible = false;
            }
            theme_fields.visible = false;
            (void)accessibility_fields.execute(action.target, session());
            break;
        default:
            return false;
    }

    return true;
}

/// @brief Repaint authored chrome using its existing instance and cached layout geometry.
void editor_view::impl::refresh_theme()
{
    if (!chrome || theme_revision == theme.context()->revision())
    {
        return;
    }

    const auto shell_paint =
        shell_visible ? shell->paint(viewport, layout, paint) : ui::paint_snapshot{};
    const auto tool_paint = active_tool && !(assets && assets->visible) && !(flow && flow->visible)
                                ? active_tool->paint(tool_bounds, layout, paint)
                                : ui::paint_snapshot{};
    chrome->recolor(theme.context()->snapshot(),
                    {.shell = shell_paint.quads(), .tool = tool_paint.quads()}, paint);
    theme_revision = theme.context()->revision();
}
} // namespace atlas::editor
