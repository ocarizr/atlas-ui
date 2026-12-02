/** @file @brief Generator drafts publish through the document's atomic preview transaction. */
#include "generation_inspector.hpp"
#include <algorithm>

namespace atlas::editor
{
/// @brief Discard drafts after selection, undo, recovery or document replacement.
void generation_inspector::synchronize(const document_session& session)
{
    if (owner_ == session.identity() && element_ == session.selected() &&
        revision_ == session.revision_id())
    {
        return;
    }

    owner_ = session.identity();
    page_ = 0;
    element_ = session.selected();
    revision_ = session.revision_id();
    const auto node =
        std::ranges::find(session.document().elements, element_, &ui_content::element::id);
    enabled_ = node->generation.has_value();
    draft_ = node->generation.value_or(ui_content::generation_definition{});
    const auto& templates = session.document().entry_templates;
    if (draft_.entry_template.empty() && !templates.empty())
    {
        draft_.entry_template = templates.front().name;
    }

    const auto sources = session.generation_sources();
    if (draft_.model.empty() && !sources.empty())
    {
        draft_.model = sources.front().first;
        draft_.collection = sources.front().second;
    }

    status_.clear();
}

/// @brief Compose bounded Atlas controls and read-only generated cell identities.
void generation_inspector::append(panel_plan& plan, const document_session& session)
{
    synchronize(session);
    const auto area = plan.inspector;
    if (area.width < 80 || area.height < 230)
    {
        return;
    }

    const auto add = [&](float offset, std::string label, std::string command)
    {
        plan.controls.push_back({{area.x + 8, area.y + offset, area.width - 16, 24},
                                 {0.14f, 0.21f, 0.30f, 1},
                                 std::move(label),
                                 {control_kind::generation, std::move(command)}});
    };
    if (!visible)
    {
        add(area.height - 170, "Item generation...", "toggle");
        return;
    }

    std::erase_if(plan.controls,
                  [&](const auto& item)
                  {
                      return item.bounds.x >= area.x && item.bounds.x < area.x + area.width &&
                             item.bounds.y >= area.y && item.bounds.y < area.y + area.height;
                  });
    add(4, "Item generation | Back", "toggle");
    std::vector<std::pair<std::string, std::string>> rows{
        {enabled_ ? "Mode: generated" : "Mode: authored", "mode"},
        {"Widget: " + draft_.entry_template, "template"},
        {"Source: " + draft_.model + "." + draft_.collection, "source"},
        {draft_.policy.capacity == ui_content::generation_capacity::dynamic ? "Capacity: dynamic"
                                                                            : "Capacity: fixed",
         "capacity"},
        {"Fixed count: " + std::to_string(draft_.policy.count) + " | +1", "count-up"},
        {"Count -1", "count-down"},
        {draft_.policy.empty == ui_content::empty_cell_policy::available
             ? "Empty: available records"
             : "Empty: explicit cells",
         "empty"},
        {"Apply | " + status_, "apply"},
        {"Realized entries: " + std::to_string(session.generation_entries().size()), "inspect"},
        {"Open widget template", "open"},
        {"Preview entries are read-only", "inspect"}};
    const auto entries = session.generation_entries();
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        const auto& item = entries[i].item;
        auto suffix = std::string{" | absent"};
        if (item.has_value())
        {
            suffix = " | key " + std::to_string(item->key);
        }

        rows.emplace_back("Cell " + std::to_string(i) + suffix, "inspect");
    }

    const auto capacity =
        std::max(std::size_t{1}, static_cast<std::size_t>((area.height - 70) / 28));
    const auto pages = (rows.size() + capacity - 1) / capacity;
    page_ %= pages;
    for (auto i = page_ * capacity; i < std::min(rows.size(), (page_ + 1) * capacity); ++i)
    {
        add(32 + static_cast<float>(i % capacity) * 28, rows[i].first, rows[i].second);
        if (rows[i].second == "open")
        {
            const auto target =
                std::ranges::find(session.document().entry_templates, draft_.entry_template,
                                  &ui_content::entry_template_reference::name);
            if (target != session.document().entry_templates.end())
            {
                plan.controls.back().action = {control_kind::assets_open,
                                               assets::format_id(target->source.id)};
            }
            else
            {
                plan.controls.back().action.kind = control_kind::none;
            }
        }
    }

    add(area.height - 30,
        "Page " + std::to_string(page_ + 1) + "/" + std::to_string(pages) + " | Next", "next");
}

/// @brief Stage settings until Apply validates and publishes one source revision.
bool generation_inspector::execute(std::string_view command, document_session& session)
{
    synchronize(session);
    if (command == "toggle")
    {
        visible = !visible;
    }
    else if (command == "next")
    {
        ++page_;
    }
    else if (command == "mode")
    {
        enabled_ = !enabled_;
    }
    else if (command == "template")
    {
        const auto& templates = session.document().entry_templates;
        if (!templates.empty())
        {
            const auto current = std::ranges::find(templates, draft_.entry_template,
                                                   &ui_content::entry_template_reference::name);
            const auto index = current == templates.end()
                                   ? 0
                                   : (static_cast<std::size_t>(current - templates.begin()) + 1) %
                                         templates.size();
            draft_.entry_template = templates[index].name;
        }
    }
    else if (command == "source")
    {
        const auto sources = session.generation_sources();
        if (!sources.empty())
        {
            const auto current =
                std::ranges::find(sources, std::pair{draft_.model, draft_.collection});
            const auto index =
                current == sources.end()
                    ? 0
                    : (static_cast<std::size_t>(current - sources.begin()) + 1) % sources.size();
            draft_.model = sources[index].first;
            draft_.collection = sources[index].second;
        }
    }
    else if (command == "capacity")
    {
        draft_.policy.capacity = draft_.policy.capacity == ui_content::generation_capacity::dynamic
                                     ? ui_content::generation_capacity::fixed
                                     : ui_content::generation_capacity::dynamic;
    }
    else if (command == "empty")
    {
        draft_.policy.empty = draft_.policy.empty == ui_content::empty_cell_policy::available
                                  ? ui_content::empty_cell_policy::explicit_cells
                                  : ui_content::empty_cell_policy::available;
    }
    else if (command == "count-up")
    {
        draft_.policy.count = std::min(std::size_t{4096}, draft_.policy.count + 1);
    }
    else if (command == "count-down")
    {
        if (draft_.policy.count)
        {
            --draft_.policy.count;
        }
    }
    else if (command == "apply")
    {
        auto value = draft_;
        if (value.policy.capacity == ui_content::generation_capacity::dynamic)
        {
            value.policy.count = 0;
        }

        (void)session.set_generation(enabled_ ? std::optional{value} : std::nullopt);
        revision_ = 0;
        synchronize(session);
        status_ = "Applied";
    }
    else if (command != "inspect")
    {
        return false;
    }

    return true;
}
} // namespace atlas::editor
