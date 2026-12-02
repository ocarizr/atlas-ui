/** @file @brief Private absence presentation lets the editor open an item widget independently. */
#pragma once
#include <atlas/ui_content/document.hpp>
#include <atlas/ui_mvvm/item_binding.hpp>

namespace atlas::editor
{
/// @brief Compile absence presentation in a private copy; preserve the authored item contract.
inline ui_content::document widget_preview(const ui_content::document& source)
{
    ui_content::validate_document(source);
    auto result = source;
    if (!result.item_context)
    {
        return result;
    }

    for (auto& node : result.elements)
    {
        for (const auto& property : node.item_properties)
        {
            const auto value = ui_mvvm::convert_property(
                property.presence ? mvvm::value{false} : property.absent, property.binding.target);
            switch (property.binding.target)
            {
                case ui::property::width:
                    node.requested.width = std::get<float>(value);
                    node.requested.width_fixed = true;
                    break;
                case ui::property::height:
                    node.requested.height = std::get<float>(value);
                    node.requested.height_fixed = true;
                    break;
                case ui::property::opacity:
                    node.requested.opacity = std::get<float>(value);
                    break;
                case ui::property::visible:
                    node.requested.visible = std::get<bool>(value);
                    break;
                default:
                    throw std::invalid_argument("Unsupported widget item preview property");
            }
        }

        node.item_properties.clear();
    }

    result.item_context.reset();
    return result;
}
} // namespace atlas::editor
