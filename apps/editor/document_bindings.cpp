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
    (void)storage.describe(context.source);
    candidate.models.push_back(std::move(context));
    publish_edit(std::move(candidate), current_.selected, std::move(mount));
    return true;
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

    const mvvm::definition* schema = nullptr;
    try
    {
        schema = &preview_->model(context).description().describe();
    }
    catch (const std::out_of_range&)
    {
        return result;
    }

    for (const auto& field : schema->fields)
    {
        try
        {
            (void)ui_mvvm::convert_property(field.initial, property);
            result.push_back(field.name);
        }
        catch (const std::invalid_argument&)
        {
            continue;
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

    const mvvm::view_model* model = nullptr;
    try
    {
        model = &preview_->model(route.model);
    }
    catch (const std::out_of_range&)
    {
        return "Preview model unavailable";
    }

    try
    {
        const auto slot = model->description().field(route.binding.source);
        const auto value = ui_mvvm::convert_property(model->read(slot), route.binding.target);
        if (const auto* boolean = std::get_if<bool>(&value))
        {
            return std::format("Resolved value | {}", *boolean);
        }

        if (const auto* text = std::get_if<std::shared_ptr<const std::string>>(&value))
        {
            return "Resolved value | " + **text;
        }

        return std::format("Resolved value | {}", std::get<float>(value));
    }
    catch (const std::out_of_range&)
    {
        return "Missing Field " + route.binding.source;
    }
    catch (const std::invalid_argument& error)
    {
        return error.what();
    }
}

/// @brief Borrow the current model only long enough to copy the Field value.
mvvm::value document_session::preview_value(const ui_content::property_binding& route) const
{
    const auto& model = preview_->model(route.model);
    return model.read(model.description().field(route.binding.source));
}

/// @brief Publish a private candidate only after typed overrides and bound targets are valid.
void document_session::set_preview_value(std::string_view context, std::string_view field,
                                         const mvvm::value& value)
{
    const auto& current_model = preview_->model(context);
    if (mvvm::type_of(value) !=
        mvvm::type_of(current_model.read(current_model.description().field(field))))
    {
        throw std::invalid_argument("Preview value must match the Field type");
    }

    for (const auto& element : document().elements)
    {
        for (const auto& route : element.properties)
        {
            if (route.model == context && route.binding.source == field)
            {
                (void)ui_mvvm::convert_property(value, route.binding.target);
            }
        }
    }

    std::vector<preview_override> overrides;
    for (const auto& entry : document().models)
    {
        const auto& model = preview_->model(entry.name);
        for (const auto& definition : model.description().describe().fields)
        {
            auto current = entry.name == context && definition.name == field
                               ? value
                               : model.read(model.description().field(definition.name));
            if (current != definition.initial)
            {
                overrides.push_back({entry.name, definition.name, std::move(current)});
            }
        }
    }

    preview_ = make_preview(document(), {}, {}, overrides);
}

/// @brief Reapply the immutable schema default without disturbing other test values.
void document_session::reset_preview_value(std::string_view context, std::string_view field)
{
    const auto& description = preview_->model(context).description();
    const auto slot = description.field(field);
    set_preview_value(context, field, description.describe().fields.at(slot.index).initial);
}

/// @brief Copy Event signatures from the preview's independent model.
std::vector<mvvm::signal_definition> document_session::model_events(std::string_view context) const
{
    try
    {
        return preview_->model(context).description().describe().events;
    }
    catch (const std::out_of_range&)
    {
        return {};
    }
}

/// @brief Publish widget-level behavior into the UI document history.
void document_session::set_widget_behavior(std::optional<ui_content::widget_behavior> behavior,
                                           std::shared_ptr<streaming::catalog_streamer> mount,
                                           const std::function<void()>& persist)
{
    auto candidate = document();
    candidate.script = std::move(behavior);
    publish_edit(std::move(candidate), current_.selected, std::move(mount), persist);
}

} // namespace atlas::editor
