/** @file @brief Accessible Atlas controls for project palette assets, with explicit Save and Use.
 */
#include "palette_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
/// @brief No storage work occurs until an explicit browser command.
palette_panel::palette_panel(palette_authoring_services services, diagnostics::services sinks)
    : model_{std::move(services), sinks}, sinks_{std::move(sinks)}
{
}

/// @brief Preserve pending values between pages; publish only controls that fit the inspector.
void palette_panel::append(panel_plan& plan)
{
    const auto area = plan.inspector;
    if (area.width < 80 || area.height < 230)
    {
        return;
    }

    const auto add = [&](float offset, std::string label, std::string command)
    {
        plan.controls.push_back({{area.x + 8, area.y + offset, area.width - 16, 24},
                                 {.14F, .21F, .30F, 1},
                                 std::move(label),
                                 {control_kind::project_palette, std::move(command)}});
    };
    if (!visible)
    {
        add(area.height - 142, "Project palettes...", "toggle");
        return;
    }

    std::erase_if(plan.controls,
                  [&](const auto& item)
                  {
                      return item.bounds.x >= area.x && item.bounds.x < area.x + area.width &&
                             item.bounds.y >= area.y && item.bounds.y < area.y + area.height;
                  });
    add(4, "Project palettes | Back", "toggle");
    std::vector<std::pair<std::string, std::string>> rows;
    if (browser_)
    {
        rows.emplace_back("Create palette", "new");
        for (const auto& item : model_.choices())
        {
            rows.emplace_back(item.name, "open:" + assets::format_id(item.reference.id));
        }
    }
    else
    {
        const auto& definition = model_.definition();
        key_ = std::min(key_, definition.colors.size() - 1);
        const auto& color = definition.colors[key_];
        const auto value = [&](std::string_view field, const std::string& current)
        {
            return editing_ == field ? std::string{text_.value()} + " |" : current;
        };
        rows = {{"Browse palettes", "browse"},
                {"Name: " + value("name", name_), "edit:name"},
                {"Contract: " + value("contract", definition.contract), "edit:contract"},
                {"Swatch: " + color.key + " | Next", "next"},
                {"Key: " + value("key", color.key), "edit:key"},
                {"Color: " + value("color", ui_content::format_color(color.value)), "edit:color"},
                {"Add swatch", "add"},
                {"Remove swatch", "remove"},
                {model_.dirty() ? "Save palette *" : "Save palette", "save"},
                {"Use saved palette in previews", "use"}};
    }

    const auto capacity =
        std::max<std::size_t>(1, static_cast<std::size_t>((area.height - 92) / 28));
    const auto pages = std::max<std::size_t>(1, (rows.size() + capacity - 1) / capacity);
    page_ %= pages;
    const auto begin = page_ * capacity;
    for (auto i = begin; i < std::min(rows.size(), begin + capacity); ++i)
    {
        add(32 + static_cast<float>(i - begin) * 28, rows[i].first, rows[i].second);
    }

    add(area.height - 56,
        "Page " + std::to_string(page_ + 1) + "/" + std::to_string(pages) + " | Next", "page");
    add(area.height - 28, status_.empty() ? "Edit field: Enter confirms, Escape cancels" : status_,
        "none");
}

} // namespace atlas::editor
