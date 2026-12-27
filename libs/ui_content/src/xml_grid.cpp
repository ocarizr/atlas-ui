/** @file @brief Strict nested XML track declarations and sparse cell metadata. */
#include "xml_layout.hpp"

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Empty axis declarations intentionally select automatic growth along that axis.
bool read_tracks(pugi::xml_node node, std::vector<ui::grid_track>& tracks)
{
    fields header{node, true};
    if (!header.finish())
    {
        return false;
    }

    tracks.clear();
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element || std::string_view{child.name()} != "track")
        {
            return false;
        }

        if (tracks.size() == 65536)
        {
            return false;
        }

        ui::grid_track track;
        fields xml{child, true};
        xml.choice("unit", track.unit, std::array{"auto", "fixed", "fraction"});
        xml.value("value", track.value);
        if (!xml.finish())
        {
            return false;
        }

        if (!expect_empty(child))
        {
            return false;
        }

        tracks.push_back(track);
    }

    return true;
}

/// @brief Track order is stable and shared by XML and prepared construction.
bool write_tracks(pugi::xml_node node, const char* name, const std::vector<ui::grid_track>& tracks)
{
    auto axis = node.append_child(name);
    for (auto track : tracks)
    {
        fields xml{axis.append_child("track"), false};
        xml.choice("unit", track.unit, std::array{"auto", "fixed", "fraction"});
        xml.value("value", track.value);
        if (!xml.finish())
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief A grid section is valid only on a grid panel, with at most one section per axis.
bool read_grid(pugi::xml_node node, element& target)
{
    if (!std::holds_alternative<ui::grid_layout>(target.panel))
    {
        return false;
    }

    ui::grid_definition definition;
    fields xml{node, true};
    xml.value("column-gap", definition.column_gap);
    xml.value("row-gap", definition.row_gap);
    if (!xml.finish())
    {
        return false;
    }

    bool rows = false;
    bool columns = false;
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        const std::string_view name = child.name();
        if (child.type() != pugi::node_element)
        {
            return false;
        }

        if (name == "rows" && !rows)
        {
            rows = true;
            if (!read_tracks(child, definition.rows))
            {
                return false;
            }
        }
        else if (name == "columns" && !columns)
        {
            columns = true;
            if (!read_tracks(child, definition.columns))
            {
                return false;
            }
        }
        else
        {
            return false;
        }
    }

    target.panel = ui::grid_layout{std::move(definition)};
    return true;
}

/// @brief Persist the exact explicit/implicit axis distinction, including empty axis elements.
bool write_grid(pugi::xml_node node, const ui::grid_layout& grid)
{
    const auto& definition = grid.definition();
    auto section = node.append_child("grid");
    auto copy = definition;
    fields xml{section, false};
    xml.value("column-gap", copy.column_gap);
    xml.value("row-gap", copy.row_gap);
    if (!xml.finish())
    {
        return false;
    }

    if (!write_tracks(section, "columns", definition.columns))
    {
        return false;
    }

    if (!write_tracks(section, "rows", definition.rows))
    {
        return false;
    }

    return true;
}

/// @brief Position is either a complete pair or absent; spans remain independently configurable.
void grid_fields(fields& xml, ui::grid_slot& slot)
{
    auto position = slot.position.value_or(ui::grid_cell{});
    const bool row = static_cast<bool>(xml.node().attribute("row"));
    const bool column = static_cast<bool>(xml.node().attribute("column"));
    if (xml.reading() && row != column)
    {
        xml.reject();
        return;
    }

    xml.optional("row", position.row, slot.position.has_value());
    xml.optional("column", position.column, slot.position.has_value());
    if (xml.reading() && row)
    {
        slot.position = position;
    }

    xml.value("row-span", slot.row_span);
    xml.value("column-span", slot.column_span);
}
} // namespace atlas::ui_content::detail
