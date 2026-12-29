/** @file @brief Validate stable IDs, hierarchy, and document-local references. */
#include "document_validation.hpp"
#include "animation_document.hpp"
#include "document_links.hpp"
#include "drag_content.hpp"
#include "generation_xml.hpp"
#include "navigation_content.hpp"
#include <atlas/ui/palette.hpp>
#include <atlas/ui_content/text_style.hpp>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Reject invalid authored identities without requiring a mounted catalog.
bool require_type(assets::asset_ref reference, assets::asset_type expected)
{
    if (reference.type != expected)
    {
        return false;
    }

    if (!assets::try_format_id(reference.id).has_value())
    {
        return false;
    }

    return true;
}

/// @brief Validate independent descriptor names and storage limits before construction.
bool validate_bindings(const element& node, const model_names& models)
{
    for (const auto key : std::array<std::string_view, 2>{node.color_key, node.material_color_key})
    {
        if (!key.empty() && !ui::valid_palette_key(key))
        {
            return false;
        }
    }

    if (!node.material_color_key.empty() && !node.material && !node.paint.material)
    {
        return false;
    }

    if (node.properties.size() > 4 || node.events.size() > 64)
    {
        return false;
    }

    std::set<ui::property> targets;
    for (const auto& event : node.events)
    {
        if (event.event > authored_event::focus_exit || event.action.empty() ||
            event.action.size() > 128 || event.arguments.size() > 32 ||
            (!event.screen.empty() && !valid_link_id(event.screen)) ||
            (!event.route.empty() && !valid_link_id(event.route)))
        {
            return false;
        }

        if (!mvvm::validate_text(event.action, 128))
        {
            return false;
        }

        if (!mvvm::validate_text(event.context, 64))
        {
            return false;
        }

        if (!event.region.empty() && !valid_link_id(event.region))
        {
            return false;
        }

        for (const auto& value : event.arguments)
        {
            if (const auto* text = std::get_if<std::string>(&value))
            {
                if (!mvvm::validate_text(*text, 4096))
                {
                    return false;
                }
            }

            if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
            {
                return false;
            }
        }
    }

    for (const auto& binding : node.properties)
    {
        if (!models.contains(binding.model) || binding.binding.source.empty() ||
            (binding.binding.target > ui::property::visible &&
             binding.binding.target != ui::property::text) ||
            (binding.binding.target == ui::property::text &&
             (node.text_box || binding.binding.mode != ui_mvvm::binding_mode::one_way)) ||
            binding.binding.mode > ui_mvvm::binding_mode::two_way ||
            !targets.insert(binding.binding.target).second)
        {
            return false;
        }
    }

    if (!check_actions(node, models, 0).has_value())
    {
        return false;
    }

    if (node.script)
    {
        if (!require_type(node.script->source, assets::asset_type::script))
        {
            return false;
        }

        if (!models.contains(node.script->model))
        {
            return false;
        }
    }

    return true;
}

/// @brief Chrome and viewport must be separate branches of the same authored UI document.
bool validate_scrollbar(const element& node, const locations& seen)
{
    if (!node.scrollbar)
    {
        return true;
    }

    const auto& bar = *node.scrollbar;
    const auto owner = seen.find(bar.viewport);
    if (owner == seen.end() ||
        !std::holds_alternative<ui::scroll_layout>(owner->second.source->panel))
    {
        return false;
    }

    for (auto current = seen.at(node.id).source; current;)
    {
        if (current->id == bar.viewport)
        {
            return false;
        }

        current = current->parent.empty() ? nullptr : seen.at(current->parent).source;
    }

    for (auto current = owner->second.source; current;)
    {
        if (current->id == node.id)
        {
            return false;
        }

        current = current->parent.empty() ? nullptr : seen.at(current->parent).source;
    }

    return ui::try_resolve_scrollbar(
               {}, {}, {{}, bar.axis, bar.minimum_thumb, bar.hide_when_zero, bar.color})
        .has_value();
}

/// @brief Report the original source and target at the compatibility boundary.
bool validate_boundaries(const document& source, const locations& seen)
{
    return check_boundaries(source, seen).has_value();
}

/// @brief Validate identity and parent order before creating any runtime handles.
bool add_element(const element& node, locations& seen, const model_names& models)
{
    if (node.text_box &&
        (!std::holds_alternative<ui::leaf_layout>(node.panel) || node.widget || node.generation ||
         !node.caption.empty() || node.decorative || !ui::valid_text_box(node.text_box->options) ||
         !valid_text_binding(*node.text_box) ||
         (node.text_box->font && !require_type(*node.text_box->font, assets::asset_type::font))))
    {
        return false;
    }

    if (!mvvm::validate_text(node.caption, 256))
    {
        return false;
    }

    if (!mvvm::validate_text(node.name, 256))
    {
        return false;
    }

    const auto status = index_element(node, seen);
    const auto* error = status.error_if();
    if (error && (error->code == link_errc::unknown || error->code == link_errc::invalid))
    {
        return false;
    }

    if (error)
    {
        return false;
    }

    if (node.paint.texture || node.paint.image ||
        (node.paint.material &&
         (node.paint.material->shader || node.paint.material->shader_source)) ||
        (!node.requested.width_fixed && node.requested.width != 0) ||
        (!node.requested.height_fixed && node.requested.height != 0))
    {
        return false;
    }

    if (node.texture)
    {
        if (!require_type(*node.texture, assets::asset_type::texture))
        {
            return false;
        }
    }

    if (node.material)
    {
        if (!require_type(*node.material, assets::asset_type::material))
        {
            return false;
        }

        if (node.paint.material || node.texture)
        {
            return false;
        }
    }

    if (!validate_bindings(node, models))
    {
        return false;
    }

    return true;
}

/// @brief Require unique routes to known script contexts before binding input.
bool validate_script(const document& source, const model_names& models)
{
    if (source.script)
    {
        if (!require_type(source.script->script.source, assets::asset_type::script))
        {
            return false;
        }

        if (!models.contains(source.script->script.model) || source.script->events.size() > 64)
        {
            return false;
        }

        std::set<std::tuple<std::string_view, std::string_view, std::string_view>> routes;
        for (const auto& route : source.script->events)
        {
            if (!mvvm::validate_text(route.event, 128))
            {
                return false;
            }

            if (!mvvm::validate_text(route.handler, 128))
            {
                return false;
            }

            if (!models.contains(route.model) || route.event.empty() || route.handler.empty() ||
                !routes.emplace(route.model, route.event, route.handler).second)
            {
                return false;
            }
        }
    }

    return true;
}
} // namespace

/// @brief Validate all document-local names before resolving any external assets.
bool validate(const document& source)
{
    if (!validate_presentation(source.presentation))
    {
        return false;
    }

    if (!within_link_limits(source))
    {
        return false;
    }

    model_names models;
    for (const auto& model : source.models)
    {
        if (!require_type(model.source, assets::asset_type::view_model))
        {
            return false;
        }

        if (!index_model(model.name, models).has_value())
        {
            return false;
        }
    }

    if (!validate_script(source, models))
    {
        return false;
    }

    locations seen;
    for (const auto& node : source.elements)
    {
        if (!add_element(node, seen, models))
        {
            return false;
        }
    }

    for (const auto& node : source.elements)
    {
        if (!node.parent.empty() && seen.at(node.parent).source->text_box)
        {
            return false;
        }

        if (!validate_drag(node))
        {
            return false;
        }

        if (node.accessible)
        {
            if (!ui::validate_accessibility(*node.accessible))
            {
                return false;
            }

            if (node.decorative)
            {
                return false;
            }

            if ((node.accessible->invoke_action || node.accessible->select_action) &&
                !node.interaction && node.events.empty() && node.actions.empty() && !node.script)
            {
                return false;
            }
        }

        if (!validate_scrollbar(node, seen))
        {
            return false;
        }
    }

    return validate_boundaries(source, seen) && validate_grids(source) &&
           validate_navigation(source) && validate_generation(source) &&
           validate_animations(source);
}
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
/// @brief Reuse descriptor validation for native authoring tools without XML transport.
bool validate_document(const document& source)
{
    return detail::validate(source);
}
} // namespace atlas::ui_content
