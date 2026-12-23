/** @file @brief Validate stable IDs, hierarchy, and document-local references. */
#include "document_validation.hpp"
#include "animation_document.hpp"
#include "document_links.hpp"
#include "drag_content.hpp"
#include "generation_xml.hpp"
#include "navigation_content.hpp"
#include <atlas/ui/palette.hpp>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Reject invalid authored identities without requiring a mounted catalog.
void require_type(assets::asset_ref reference, assets::asset_type expected)
{
    if (reference.type != expected)
    {
        throw std::invalid_argument("Invalid UI asset reference type");
    }

    (void)assets::format_id(reference.id);
}

/// @brief Validate independent descriptor names and storage limits before construction.
void validate_bindings(const element& node, const model_names& models)
{
    for (const auto key : std::array<std::string_view, 2>{node.color_key, node.material_color_key})
    {
        if (!key.empty() && !ui::valid_palette_key(key))
        {
            throw std::invalid_argument("Invalid semantic color key");
        }
    }

    if (!node.material_color_key.empty() && !node.material && !node.paint.material)
    {
        throw std::invalid_argument("Material color key requires a material");
    }

    if (node.properties.size() > 4 || node.events.size() > 64)
    {
        throw std::invalid_argument("UI element descriptor limit exceeded");
    }

    std::set<ui::property> targets;
    for (const auto& event : node.events)
    {
        if (event.event > authored_event::focus_exit || event.action.empty() ||
            event.action.size() > 128 || event.arguments.size() > 32 ||
            (!event.screen.empty() && !valid_link_id(event.screen)) ||
            (!event.route.empty() && !valid_link_id(event.route)))
        {
            throw std::invalid_argument("Invalid UI event/action binding");
        }

        mvvm::validate_text(event.action, 128);
        mvvm::validate_text(event.context, 64);
        if (!event.region.empty() && !valid_link_id(event.region))
        {
            throw std::invalid_argument("Invalid event submenu region");
        }

        for (const auto& value : event.arguments)
        {
            if (const auto* text = std::get_if<std::string>(&value))
            {
                mvvm::validate_text(*text, 4096);
            }

            if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
            {
                throw std::invalid_argument("Nonfinite UI event argument");
            }
        }
    }

    for (const auto& binding : node.properties)
    {
        if (!models.contains(binding.model) || binding.binding.source.empty() ||
            (binding.binding.target > ui::property::visible &&
             binding.binding.target != ui::property::text) ||
            (binding.binding.target == ui::property::text &&
             binding.binding.mode != ui_mvvm::binding_mode::one_way) ||
            binding.binding.mode > ui_mvvm::binding_mode::two_way ||
            !targets.insert(binding.binding.target).second)
        {
            throw std::invalid_argument("Invalid or duplicate UI property binding");
        }
    }

    if (!check_actions(node, models, 0).has_value())
    {
        throw std::invalid_argument("Invalid UI action binding");
    }

    if (node.script)
    {
        require_type(node.script->source, assets::asset_type::script);
        if (!models.contains(node.script->model))
        {
            throw std::invalid_argument("Unknown UI behavior model: " + node.script->model);
        }
    }
}

/// @brief Chrome and viewport must be separate branches of the same authored UI document.
void validate_scrollbar(const element& node, const locations& seen)
{
    if (!node.scrollbar)
    {
        return;
    }

    const auto& bar = *node.scrollbar;
    const auto owner = seen.find(bar.viewport);
    if (owner == seen.end() ||
        !std::holds_alternative<ui::scroll_layout>(owner->second.source->panel))
    {
        throw std::invalid_argument("Unknown scroll viewport on scrollbar: " + node.id);
    }

    for (auto current = seen.at(node.id).source; current;)
    {
        if (current->id == bar.viewport)
        {
            throw std::invalid_argument("Scrollbar must be outside its viewport subtree");
        }

        current = current->parent.empty() ? nullptr : seen.at(current->parent).source;
    }

    for (auto current = owner->second.source; current;)
    {
        if (current->id == node.id)
        {
            throw std::invalid_argument("Scrollbar cannot contain its viewport");
        }

        current = current->parent.empty() ? nullptr : seen.at(current->parent).source;
    }

    (void)ui::resolve_scrollbar({}, {},
                                {{}, bar.axis, bar.minimum_thumb, bar.hide_when_zero, bar.color});
}

/// @brief Report the original source and target at the compatibility boundary.
void validate_boundaries(const document& source, const locations& seen)
{
    const auto links = check_boundaries(source, seen);
    if (const auto* error = links.error_if())
    {
        const auto& node = source.elements[error->index];
        const auto& edge = error->field == "horizontal-boundary" ? node.horizontal : node.vertical;
        const auto boundary_source = edge ? edge->source : std::string{error->field};
        throw std::invalid_argument("Invalid UI sibling boundary: " + node.id + " -> " +
                                    boundary_source);
    }
}

/// @brief Validate identity and parent order before creating any runtime handles.
void add_element(const element& node, locations& seen, const model_names& models)
{
    mvvm::validate_text(node.caption, 256);
    mvvm::validate_text(node.name, 256);
    const auto status = index_element(node, seen);
    const auto* error = status.error_if();
    if (error && (error->code == link_errc::unknown || error->code == link_errc::invalid))
    {
        throw std::invalid_argument("Invalid UI element ID or parent: " + node.id + " -> " +
                                    node.parent);
    }

    if (error)
    {
        throw std::invalid_argument("Duplicate UI element ID or depth limit exceeded: " + node.id);
    }

    if (node.paint.texture || node.paint.image ||
        (node.paint.material &&
         (node.paint.material->shader || node.paint.material->shader_source)) ||
        (!node.requested.width_fixed && node.requested.width != 0) ||
        (!node.requested.height_fixed && node.requested.height != 0))
    {
        throw std::invalid_argument("Non-authoring UI element state: " + node.id);
    }

    if (node.texture)
    {
        require_type(*node.texture, assets::asset_type::texture);
    }

    if (node.material)
    {
        require_type(*node.material, assets::asset_type::material);
        if (node.paint.material || node.texture)
        {
            throw std::invalid_argument(
                "Material assets own their shader values and texture pairing");
        }
    }

    validate_bindings(node, models);
}
} // namespace

/// @brief Validate all document-local names before resolving any external assets.
void validate(const document& source)
{
    validate_presentation(source.presentation);
    if (!within_link_limits(source))
    {
        throw std::invalid_argument("UI document element or model count outside its limit");
    }

    model_names models;
    for (const auto& model : source.models)
    {
        require_type(model.source, assets::asset_type::view_model);
        if (!index_model(model.name, models).has_value())
        {
            throw std::invalid_argument("Invalid or duplicate UI model context: " + model.name);
        }
    }

    if (source.script)
    {
        require_type(source.script->script.source, assets::asset_type::script);
        if (!models.contains(source.script->script.model) || source.script->events.size() > 64)
        {
            throw std::invalid_argument("Invalid widget behavior context or Event route count");
        }

        std::set<std::tuple<std::string_view, std::string_view, std::string_view>> routes;
        for (const auto& route : source.script->events)
        {
            mvvm::validate_text(route.event, 128);
            mvvm::validate_text(route.handler, 128);
            if (!models.contains(route.model) || route.event.empty() || route.handler.empty() ||
                !routes.emplace(route.model, route.event, route.handler).second)
            {
                throw std::invalid_argument("Invalid or duplicate widget Event route: " +
                                            route.event);
            }
        }
    }

    locations seen;
    for (const auto& node : source.elements)
    {
        try
        {
            add_element(node, seen, models);
        }
        catch (const std::invalid_argument& error)
        {
            throw std::invalid_argument("UI element " + node.id + ": " + error.what());
        }
    }

    for (const auto& node : source.elements)
    {
        validate_drag(node);
        if (node.accessible)
        {
            ui::validate_accessibility(*node.accessible);
            if (node.decorative)
            {
                throw std::invalid_argument(
                    "decorative UI element cannot declare accessible semantics");
            }

            if ((node.accessible->invoke_action || node.accessible->select_action) &&
                !node.interaction && node.events.empty() && node.actions.empty() && !node.script)
            {
                throw std::invalid_argument("accessible action requires a semantic input handler");
            }
        }

        validate_scrollbar(node, seen);
    }

    validate_boundaries(source, seen);
    validate_grids(source);
    validate_navigation(source);
    validate_generation(source);
    validate_animations(source);
}
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
/// @brief Reuse descriptor validation for native authoring tools without XML transport.
void validate_document(const document& source)
{
    detail::validate(source);
}
} // namespace atlas::ui_content
