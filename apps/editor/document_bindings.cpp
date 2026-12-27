/** @file @brief Transactions for ViewModel contexts, property bindings and widget behavior. */
#include "document_session.hpp"
#include <algorithm>
#include <atlas/ui_mvvm/item_binding.hpp>
#include <format>

namespace atlas::editor
{
/// @brief Validate an attached context using the latest catalog before committing history.
bool document_session::attach_model(ui_content::model_context context,
                                    std::shared_ptr<streaming::catalog_streamer> mount)
{
    auto candidate = document();
    const auto& storage = mount ? *mount : asset_mount_ ? *asset_mount_ : options_.storage;
    if (!storage.try_metadata(context.source).has_value())
    {
        return false;
    }

    candidate.models.push_back(std::move(context));
    return publish_edit(std::move(candidate), current_.selected, std::move(mount));
}

/// @brief Filter against the same default conversion used by runtime.
std::vector<std::string> document_session::compatible_fields(std::string_view context,
                                                             ui::property property) const
{
    std::vector<std::string> result;
    if (std::ranges::find(document().models, context, &ui_content::model_context::name) ==
        document().models.end())
    {
        return result;
    }

    const auto* model = preview_->try_model(context);
    if (!model)
    {
        return result;
    }

    for (const auto& field : model->description().describe().fields)
    {
        if (ui_mvvm::convert_property(field.initial, property))
        {
            result.push_back(field.name);
        }
    }

    return result;
}

/// @brief Replace one route without changing its literal.
bool document_session::set_property_binding(ui::property property, std::string_view context,
                                            std::string_view field)
{
    const auto compatible = compatible_fields(context, property);
    if (std::ranges::find(compatible, field) == compatible.end())
    {
        return false;
    }

    return edit_element(selected(),
                        [&](auto& node)
                        {
                            std::erase_if(node.properties,
                                          [property](const auto& route)
                                          {
                                              return route.binding.target == property;
                                          });
                            node.properties.push_back(
                                {std::string{context}, {std::string{field}, property}});
                        });
}

/// @brief Rebuild from the authored literal after retiring a binding.
bool document_session::remove_property_binding(ui::property property)
{
    const auto node = std::ranges::find(document().elements, selected(), &ui_content::element::id);
    if (std::ranges::none_of(node->properties,
                             [property](const auto& route)
                             {
                                 return route.binding.target == property;
                             }))
    {
        return false;
    }

    return edit_element(selected(),
                        [property](auto& target)
                        {
                            std::erase_if(target.properties,
                                          [property](const auto& route)
                                          {
                                              return route.binding.target == property;
                                          });
                        });
}

/// @brief Report the resolved typed value or the source resolution error.
std::string
document_session::property_binding_value(const ui_content::property_binding& route) const
{
    if (std::ranges::find(document().models, route.model, &ui_content::model_context::name) ==
        document().models.end())
    {
        return "Missing context " + route.model;
    }

    const auto* model = preview_->try_model(route.model);
    if (!model)
    {
        return "Preview model unavailable";
    }

    const auto source = model->try_read(route.binding.source);
    if (!source)
    {
        return "Missing Field " + route.binding.source;
    }

    const auto value = ui_mvvm::convert_property(*source, route.binding.target);
    if (!value)
    {
        return "Invalid Field conversion";
    }

    if (const auto* boolean = std::get_if<bool>(&*value))
    {
        return std::format("Resolved value | {}", *boolean);
    }

    if (const auto* text = std::get_if<std::shared_ptr<const std::string>>(&*value))
    {
        return "Resolved value | " + **text;
    }

    return std::format("Resolved value | {}", std::get<float>(*value));
}

/// @brief Borrow the current model only long enough to copy the Field value.
std::optional<mvvm::value>
document_session::preview_value(const ui_content::property_binding& route) const
{
    const auto* model = preview_->try_model(route.model);
    return model ? model->try_read(route.binding.source) : std::nullopt;
}

/// @brief Publish a private candidate only after typed overrides and bound targets are valid.
bool document_session::set_preview_value(std::string_view context, std::string_view field,
                                         const mvvm::value& value)
{
    const auto* current_model = preview_->try_model(context);
    const auto original = current_model ? current_model->try_read(field) : std::nullopt;
    if (!original || mvvm::type_of(value) != mvvm::type_of(*original))
    {
        return false;
    }

    for (const auto& element : document().elements)
    {
        for (const auto& route : element.properties)
        {
            if (route.model == context && route.binding.source == field)
            {
                if (!ui_mvvm::convert_property(value, route.binding.target))
                {
                    return false;
                }
            }
        }
    }

    std::vector<preview_override> overrides;
    for (const auto& entry : document().models)
    {
        const auto* model = preview_->try_model(entry.name);
        if (!model)
        {
            return false;
        }

        for (const auto& definition : model->description().describe().fields)
        {
            auto stored = model->try_read(definition.name);
            if (!stored)
            {
                return false;
            }

            auto current = entry.name == context && definition.name == field ? value : *stored;
            if (current != definition.initial)
            {
                overrides.push_back({entry.name, definition.name, std::move(current)});
            }
        }
    }

    auto ready = make_preview(document(), {}, {}, overrides);
    if (!ready)
    {
        return false;
    }

    preview_ = std::move(ready);
    return true;
}

/// @brief Reapply the immutable schema default without disturbing other test values.
bool document_session::reset_preview_value(std::string_view context, std::string_view field)
{
    const auto* model = preview_->try_model(context);
    if (!model)
    {
        return false;
    }

    const auto& description = model->description();
    const auto slot = description.find_field(field);
    return slot &&
           set_preview_value(context, field, description.describe().fields[slot->index].initial);
}

/// @brief Copy Event signatures from the preview's independent model.
std::vector<mvvm::signal_definition> document_session::model_events(std::string_view context) const
{
    const auto* model = preview_->try_model(context);
    if (!model)
    {
        return {};
    }

    return model->description().describe().events;
}

/// @brief Publish widget-level behavior into the UI document history.
bool document_session::set_widget_behavior(std::optional<ui_content::widget_behavior> behavior,
                                           std::shared_ptr<streaming::catalog_streamer> mount,
                                           const std::function<bool()>& persist)
{
    auto candidate = document();
    candidate.script = std::move(behavior);
    return publish_edit(std::move(candidate), current_.selected, std::move(mount), persist);
}

} // namespace atlas::editor
