/** @file @brief Candidate-first authoring operations over stable element IDs. */
#include "document_session.hpp"
#include <algorithm>
#include <map>
#include <set>

namespace atlas::editor
{
namespace
{
/// @brief Parent-before-child authored descriptors.
using nodes = std::vector<ui_content::element>;
/// @brief Maximum authoring descriptors accepted by the editor preview.
constexpr std::size_t element_limit = 256;

/// @brief Resolve a stable ID without retaining a runtime handle.
auto find(auto& elements, std::string_view id)
{
    return std::ranges::find(elements, id, &ui_content::element::id);
}

/// @brief Build a supported preset using the authored panel policies.
ui_content::element make_element(element_type type, std::string id, std::string parent)
{
    const std::array<ui::panel_layout, element_type_names.size()> panels{
        ui::overlay_layout{},  ui::leaf_layout{},   ui::size_box_layout{}, ui::horizontal_layout{},
        ui::vertical_layout{}, ui::canvas_layout{}, ui::scroll_layout{},   ui::grid_layout{}};
    ui_content::element element;
    element.id = std::move(id);
    element.parent = std::move(parent);
    element.panel = panels.at(static_cast<std::size_t>(type));
    if (type == element_type::visual)
    {
        element.requested = {.width = 120, .height = 42, .width_fixed = true, .height_fixed = true};
        element.paint.fill = true;
        element.paint.color = {0.20F, 0.55F, 0.81F, 1};
    }

    return element;
}

/// @brief Check direct child ownership, arity and Grid capacity.
std::string parent_rejection(const nodes& elements, std::string_view parent)
{
    const auto target = find(elements, parent);
    if (target == elements.end())
    {
        return "Choose an existing parent";
    }

    if (target->generation)
    {
        return "Generated containers own their children";
    }

    if (target->widget)
    {
        return "Widget instances own their source children";
    }

    if (std::holds_alternative<ui::leaf_layout>(target->panel))
    {
        return "A visual leaf cannot contain children";
    }

    const bool single = std::holds_alternative<ui::scroll_layout>(target->panel) ||
                        std::holds_alternative<ui::size_box_layout>(target->panel);
    if (single &&
        std::ranges::find(elements, parent, &ui_content::element::parent) != elements.end())
    {
        return "The content slot is occupied";
    }

    if (const auto* grid = std::get_if<ui::grid_layout>(&target->panel))
    {
        std::vector<ui::grid_slot> slots;
        for (const auto& node : elements)
        {
            if (node.parent == parent)
            {
                slots.push_back(node.grid.value_or(ui::grid_slot{}));
            }
        }

        slots.emplace_back();
        try
        {
            ui::resolve_grid_slots(*grid, slots, slots);
        }
        catch (const std::invalid_argument& error)
        {
            return error.what();
        }
        catch (const std::overflow_error& error)
        {
            return error.what();
        }
    }

    return {};
}

/// @brief Collect subtree IDs even when unrelated declarations are interleaved.
std::set<std::string, std::less<>> subtree_ids(const nodes& elements, std::string_view root)
{
    std::set<std::string, std::less<>> ids{std::string{root}};
    for (const auto& element : elements)
    {
        if (ids.contains(element.parent))
        {
            ids.insert(element.id);
        }
    }

    return ids;
}

/// @brief Discard relationships owned by the old parent when changing domains.
void clear_slot(ui_content::element& node)
{
    node.canvas.reset();
    node.stack.reset();
    node.grid.reset();
    node.horizontal.reset();
    node.vertical.reset();
}

/// @brief Match the neighboring stack key or append after the current stack keys.
void set_stack_order(const nodes& elements, ui_content::element& source,
                     const ui_content::element& destination, hierarchy_position position)
{
    const auto& panel = find(elements, source.parent)->panel;
    if (std::holds_alternative<ui::horizontal_layout>(panel) ||
        std::holds_alternative<ui::vertical_layout>(panel))
    {
        auto slot = source.stack.value_or(ui::stack_slot{});
        if (position == hierarchy_position::inside)
        {
            for (const auto& node : elements)
            {
                if (node.parent == source.parent)
                {
                    slot.order = std::max(slot.order, node.stack.value_or(ui::stack_slot{}).order);
                }
            }
        }
        else
        {
            slot.order = destination.stack.value_or(ui::stack_slot{}).order;
        }

        if (source.stack || slot != ui::stack_slot{})
        {
            source.stack = slot;
        }
    }
}

/// @brief Stage a move in a private document and validate all retained references.
std::string prepare_move(ui_content::document& candidate, std::string_view source,
                         std::string_view destination, hierarchy_position position)
{
    auto& elements = candidate.elements;
    const auto from = find(elements, source);
    const auto to = find(elements, destination);
    if (from == elements.end() || to == elements.end() || source == destination)
    {
        return "Choose a different existing element";
    }

    const auto parent = position == hierarchy_position::inside ? to->id : to->parent;
    if (from->parent.empty() || parent.empty())
    {
        return "The document must retain one root";
    }

    const auto ids = subtree_ids(elements, source);
    if (ids.contains(parent))
    {
        return "An element cannot move inside its own subtree";
    }

    if (from->parent != parent)
    {
        if (from->horizontal || from->vertical)
        {
            return "Remove the element's sibling constraints before moving to another parent";
        }

        if (auto reason = parent_rejection(elements, parent); !reason.empty())
        {
            return reason;
        }

        from->parent = parent;
        clear_slot(*from);
    }
    else if (position == hierarchy_position::inside)
    {
        return "The element already belongs to this parent";
    }

    set_stack_order(elements, *from, *to, position);

    nodes moved;
    std::ranges::copy_if(elements, std::back_inserter(moved),
                         [&](const auto& node)
                         {
                             return ids.contains(node.id);
                         });
    std::erase_if(elements,
                  [&](const auto& node)
                  {
                      return ids.contains(node.id);
                  });
    auto insertion = elements.end();
    if (position != hierarchy_position::inside)
    {
        insertion = find(elements, destination);
        if (position == hierarchy_position::after)
        {
            ++insertion;
        }
    }

    elements.insert(insertion, std::make_move_iterator(moved.begin()),
                    std::make_move_iterator(moved.end()));
    try
    {
        ui_content::validate_document(candidate);
        return {};
    }
    catch (const std::invalid_argument& error)
    {
        return error.what();
    }
    catch (const std::overflow_error& error)
    {
        return error.what();
    }
}
} // namespace

/// @brief Return the reason an insertion is unavailable at the requested parent.
std::string document_session::insertion_rejection(std::string_view parent) const
{
    const auto& elements = document().elements;
    return elements.size() >= element_limit ? "The document element limit has been reached"
                                            : parent_rejection(elements, parent);
}

/// @brief Evaluate a hierarchy transfer without publishing changes.
std::string document_session::move_rejection(std::string_view source, std::string_view destination,
                                             hierarchy_position position) const
{
    auto candidate = document();
    return prepare_move(candidate, source, destination, position);
}

/// @brief Use the same preflight for compatibility drag targets.
bool document_session::can_reparent(std::string_view source, std::string_view destination) const
{
    return move_rejection(source, destination, hierarchy_position::inside).empty();
}

/// @brief Move into a container through the same hierarchy transaction.
bool document_session::reparent(std::string_view source, std::string_view destination)
{
    return move_element(source, destination, hierarchy_position::inside);
}

/// @brief Publish candidate authoring and preview together after validation.
bool document_session::publish_hierarchy(ui_content::document source, std::string selected)
{
    try
    {
        publish_edit(std::move(source), std::move(selected));
        return true;
    }
    catch (const std::invalid_argument& error)
    {
        diagnostics::write(options_.diagnostics, diagnostics::log_level::warning,
                           "editor.hierarchy", error.what());
        return false;
    }
    catch (const std::overflow_error& error)
    {
        diagnostics::write(options_.diagnostics, diagnostics::log_level::warning,
                           "editor.hierarchy", error.what());
        return false;
    }
}

/// @brief Create one typed child under an eligible container.
bool document_session::insert_element(element_type type, std::string_view parent)
{
    if (!insertion_rejection(parent).empty())
    {
        return false;
    }

    auto candidate = document();
    auto id = allocate_element_id(candidate);
    candidate.elements.push_back(make_element(type, id, std::string{parent}));
    return publish_hierarchy(std::move(candidate), std::move(id));
}

/// @brief Resolve a placed asset before assembling a private source and preview.
bool document_session::insert_widget(std::string_view parent, assets::asset_ref reference,
                                     std::string_view name)
{
    if (!widget_rejection(reference, parent).empty())
    {
        return false;
    }

    auto candidate = document();
    auto id = allocate_element_id(candidate);
    auto widget = make_element(element_type::overlay, id, std::string{parent});
    widget.name = name;
    widget.widget = reference;
    candidate.elements.push_back(std::move(widget));
    return publish_hierarchy(std::move(candidate), std::move(id));
}

/// @brief Verify source identity and ownership before trying to realize a standalone widget.
std::string document_session::widget_rejection(assets::asset_ref reference,
                                               std::string_view parent) const
{
    if (document().presentation.type == assets::asset_type::widget)
    {
        return "Widget sources cannot include widget instances";
    }

    if (auto reason = insertion_rejection(parent); !reason.empty())
    {
        return reason;
    }

    const auto& storage = asset_mount_ ? *asset_mount_ : options_.storage;
    try
    {
        (void)storage.describe(reference);
    }
    catch (const std::out_of_range&)
    {
        return "The project widget asset is unavailable";
    }

    return reference.type == assets::asset_type::widget ? "" : "Choose a widget asset";
}

/// @brief Move a subtree relative to a sibling or container in one revision.
bool document_session::move_element(std::string_view source, std::string_view destination,
                                    hierarchy_position position)
{
    auto candidate = document();
    if (!prepare_move(candidate, source, destination, position).empty())
    {
        return false;
    }

    return publish_hierarchy(std::move(candidate), std::string{source});
}

/// @brief Transfer the outer slot to a new wrapper and preserve subtree identities.
bool document_session::wrap_element(std::string_view source, element_type type)
{
    auto candidate = document();
    auto& elements = candidate.elements;
    const auto target = find(elements, source);
    if (target == elements.end() || elements.size() >= element_limit ||
        type == element_type::visual)
    {
        return false;
    }

    auto id = allocate_element_id(candidate);
    auto wrapper = make_element(type, id, target->parent);
    wrapper.canvas = target->canvas;
    wrapper.stack = target->stack;
    wrapper.grid = target->grid;
    wrapper.horizontal = target->horizontal;
    wrapper.vertical = target->vertical;
    wrapper.paint.layer = target->paint.layer;
    for (auto& node : elements)
    {
        for (auto* edge : {&node.horizontal, &node.vertical})
        {
            if (*edge && (*edge)->source == source)
            {
                (*edge)->source = id;
            }
        }
    }

    target->parent = id;
    clear_slot(*target);
    elements.insert(target, std::move(wrapper));
    return publish_hierarchy(std::move(candidate), std::move(id));
}

/// @brief Copy a subtree and remap document-local links inside the copy.
bool document_session::duplicate_element(std::string_view source)
{
    auto candidate = document();
    auto& elements = candidate.elements;
    const auto root = find(elements, source);
    if (root == elements.end() || !insertion_rejection(root->parent).empty())
    {
        return false;
    }

    const auto ids = subtree_ids(elements, source);
    if (ids.size() > element_limit - elements.size())
    {
        return false;
    }

    std::map<std::string, std::string, std::less<>> copies;
    for (const auto& id : ids)
    {
        copies.emplace(id, allocate_element_id(candidate));
    }

    auto remap = [&](std::string& id)
    {
        if (const auto copy = copies.find(id); copy != copies.end())
        {
            id = copy->second;
        }
    };
    nodes duplicates;
    for (const auto& node : elements)
    {
        if (!ids.contains(node.id))
        {
            continue;
        }

        auto& copy = duplicates.emplace_back(node);
        remap(copy.id);
        remap(copy.parent);
        if (copy.id == copies.at(root->id) && copy.grid)
        {
            copy.grid->position.reset();
        }

        for (auto* edge : {&copy.horizontal, &copy.vertical})
        {
            if (*edge)
            {
                remap((*edge)->source);
            }
        }

        if (copy.scrollbar)
        {
            remap(copy.scrollbar->viewport);
        }

        if (copy.focus)
        {
            for (auto& destination : copy.focus->destinations)
            {
                remap(destination);
            }
        }
    }

    const auto selected_id = copies.at(root->id);
    elements.insert(root + 1, std::make_move_iterator(duplicates.begin()),
                    std::make_move_iterator(duplicates.end()));
    return publish_hierarchy(std::move(candidate), selected_id);
}

/// @brief Convert one Overlay’s legacy layers into equivalent sibling paint order.
bool document_session::normalize_overlay_layers(std::string_view parent)
{
    auto candidate = document();
    auto& elements = candidate.elements;
    const auto target = find(elements, parent);
    if (target == elements.end() || !std::holds_alternative<ui::overlay_layout>(target->panel) ||
        target->generation)
    {
        return false;
    }

    nodes children;
    for (const auto& node : elements)
    {
        if (node.parent == parent)
        {
            children.push_back(node);
        }
    }

    if (std::ranges::all_of(children,
                            [](const auto& node)
                            {
                                return node.paint.layer == 0;
                            }))
    {
        return false;
    }

    std::ranges::stable_sort(children, std::ranges::greater{},
                             [](const auto& node)
                             {
                                 return node.paint.layer;
                             });
    // Move direct child descriptors ahead of their descendants without disturbing subtree order.
    const auto first = target - elements.begin() + 1;
    std::erase_if(elements,
                  [parent](const auto& node)
                  {
                      return node.parent == parent;
                  });
    for (auto& child : children)
    {
        child.paint.layer = 0;
    }

    elements.insert(elements.begin() + first, std::make_move_iterator(children.begin()),
                    std::make_move_iterator(children.end()));
    return publish_hierarchy(std::move(candidate), std::string{selected()});
}

} // namespace atlas::editor
