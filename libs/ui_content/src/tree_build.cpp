/** @file @brief Construct native-free UI state from validated authored descriptors. */
#include "tree_build.hpp"

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Translate authored optional dimensions into the existing absolute command vocabulary.
bool initial_properties(ui::command_buffer& commands, ui::element_handle target,
                        const ui::requested_properties& values)
{
    constexpr std::uint64_t bootstrap_producer = 1;
    if (values.width_fixed)
    {
        if (!commands.set(target, ui::property::width, values.width, bootstrap_producer))
        {
            return false;
        }
    }

    if (values.height_fixed)
    {
        if (!commands.set(target, ui::property::height, values.height, bootstrap_producer))
        {
            return false;
        }
    }

    if (values.opacity != 1.f)
    {
        if (!commands.set(target, ui::property::opacity, values.opacity, bootstrap_producer))
        {
            return false;
        }
    }

    if (!values.visible)
    {
        if (!commands.set(target, ui::property::visible, values.visible, bootstrap_producer))
        {
            return false;
        }
    }

    return true;
}

/// @brief Reuse native UI invariant checks for typed panel, paint, and parent-owned slots.
bool metadata(ui::element_tree& tree, ui::element_handle target, const element& node)
{
    if (!tree.set_layout(target, node.layout))
    {
        return false;
    }

    if (!tree.set_panel(target, node.panel))
    {
        return false;
    }

    if (!tree.set_visual(target, node.visual))
    {
        return false;
    }

    if (!tree.set_paint(target, node.paint))
    {
        return false;
    }

    if (node.grid)
    {
        if (!tree.set_grid_slot(target, *node.grid))
        {
            return false;
        }
    }

    if (node.canvas)
    {
        if (!tree.set_canvas_slot(target, *node.canvas))
        {
            return false;
        }
    }

    if (node.stack)
    {
        if (!tree.set_stack_slot(target, *node.stack))
        {
            return false;
        }
    }

    return true;
}

/// @brief Resolve an authored sibling ID into a checked handle for the new tree only.
std::optional<ui::boundary_relation> resolve_boundary(const elements& ids,
                                                      const std::optional<sibling_boundary>& source)
{
    if (!source)
    {
        return std::nullopt;
    }

    return ui::boundary_relation{ids.at(source->source), source->side, source->gap, source->sizing,
                                 source->overflow};
}
} // namespace

/// @brief Authored roots and generated entry subtrees share exact metadata/scalar construction.
bool configure_element(ui::element_tree& tree, ui::element_handle target, const element& source)
{
    if (!metadata(tree, target, source))
    {
        return false;
    }

    if (!initial_properties(tree.commands(), target, source.requested))
    {
        return false;
    }

    const auto& caption = source.text_box ? source.text_box->options.value : source.caption;
    if (!caption.empty())
    {
        if (!tree.commands().set(target, ui::property::text,
                                 std::make_shared<const std::string>(caption), 1))
        {
            return false;
        }
    }

    return true;
}

/// @brief The private tree can be discarded on any validation error.
elements build_tree(ui::element_tree& tree, const document& source)
{
    elements ids;
    if (!tree.commands().begin_frame(1))
    {
        return {};
    }

    for (const auto& node : source.elements)
    {
        const auto parent = node.parent.empty() ? ui::element_handle{} : ids.at(node.parent);
        const auto target = tree.create(parent);
        if (!tree.contains(target))
        {
            return {};
        }

        ids.emplace(node.id, target);
        if (!configure_element(tree, target, node))
        {
            return {};
        }
    }

    if (!tree.apply(tree.commands().seal()))
    {
        return {};
    }

    if (!link_elements(tree, ids, source))
    {
        return {};
    }

    return ids;
}

/// @brief Local links never resolve across another entry's independent ID namespace.
bool link_elements(ui::element_tree& tree, const elements& ids, const document& source)
{
    for (const auto& node : source.elements)
    {
        if (node.scrollbar)
        {
            const auto& bar = *node.scrollbar;
            if (!tree.set_scrollbar(ids.at(node.id),
                                    {ids.at(bar.viewport), bar.axis, bar.minimum_thumb,
                                     bar.hide_when_zero, bar.color}))
            {
                return false;
            }
        }

        if (!node.horizontal && !node.vertical)
        {
            continue;
        }

        if (!tree.set_boundaries(ids.at(node.id), {resolve_boundary(ids, node.horizontal),
                                                   resolve_boundary(ids, node.vertical)}))
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail
