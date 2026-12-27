/** @file @brief Bounded graph commands and independent document lifecycle. */
#include "flow_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
/// @brief Create typed declarations and same-region connections with stable identities.
bool flow_panel::create_command(std::string_view action, document_session& ui)
{
    using enum editor_flow::item_kind;
    const auto selection = tool_.selection();
    const auto item = selection.empty() ? editor_flow::item_ref{} : selection.front();
    const auto& graph = document_.edit().current().graph;
    if (action == "screen" || action == "context-screen")
    {
        const auto id = tool_.allocate_id("screen_");
        auto destination = std::ranges::find(graph.regions, region_, &ui_content::flow_region::id);
        if (destination == graph.regions.end())
        {
            destination =
                std::ranges::find(graph.regions, std::string{}, &ui_content::flow_region::owner);
        }

        if (destination == graph.regions.end())
        {
            reject("Add or select a destination region");
            return true;
        }

        const auto fallback =
            destination->owner.empty() ? assets::asset_type::menu : assets::asset_type::submenu;
        const auto columns = std::max(
            std::size_t{1}, static_cast<std::size_t>(std::max(0.F, graph_bounds_.width) / 220.F));
        const auto count = graph.screens.size();
        const auto row = count / columns;
        editor_flow::point position{24 + static_cast<double>(count % columns) * 220,
                                    24 + static_cast<double>(row) * 90};
        if (action == "context-screen" && context_at_)
        {
            position = {context_at_->x - graph_bounds_.x, context_at_->y - graph_bounds_.y};
        }

        context_at_.reset();
        tool_.add_screen({id, destination->id, {{}, fallback}}, tool_.to_graph(position),
                         "Screen " + std::to_string(count + 1));
        tool_.select({screen, id});
    }
    else if (action == "region")
    {
        region_ = tool_.allocate_id("region_");
        const auto owner = item.kind == screen ? item.id : std::string{};
        tool_.add_region(
            {region_, "", owner, owner.empty() ? "" : std::string{ui.selected()}, true});
        tool_.select({region, region_});
    }
    else if (action == "connect")
    {
        if (selection.size() != 2 || selection[0].kind != screen || selection[1].kind != screen)
        {
            reject("M-select source then destination before Connect");
            return true;
        }

        tool_.connect_screens(selection[0].id, selection[1].id);
    }
    else if (action == "history-route" && item.kind == screen)
    {
        const auto id = tool_.allocate_id("route_");
        tool_.connect({id, item.id, "", ui_content::flow_operation::back});
        tool_.select({transition, id});
    }
    else
    {
        return false;
    }

    return true;
}

/// @brief Route graph and history commands after all Atlas callbacks have returned.
bool flow_panel::command(std::string_view action, document_session& ui)
{
    if (create_command(action, ui) || binding_command(action, ui) || choice_command(action))
    {
        return true;
    }

    if (action == "delete")
    {
        tool_.erase_selection();
    }
    else if (action == "save")
    {
        status_ = document_.save_if_resolved()
                      ? "Flow draft saved"
                      : "Recover or discard the pending Flow draft before saving.";
    }
    else if (action == "undo")
    {
        if (document_.edit().undo() && tool_.selection().empty())
        {
            tool_.select(document_.edit().current().selection);
        }
    }
    else if (action == "redo")
    {
        if (document_.edit().redo() && tool_.selection().empty())
        {
            tool_.select(document_.edit().current().selection);
        }
    }
    else if (action == "recover")
    {
        if (document_.recover())
        {
            tool_.select(document_.edit().current().selection);
        }
    }
    else if (action == "discard")
    {
        if (!document_.discard_recovery())
        {
            reject("Cannot discard recovery");
        }
    }
    else if (action == "page")
    {
        ++page_;
    }
    else if (action == "outline-page")
    {
        ++outline_page_;
    }
    else if (action == "diagnostics")
    {
        diagnostics_open_ = !diagnostics_open_;
        return true;
    }
    else if (action == "zoom+" || action == "zoom-")
    {
        tool_.zoom_at(action == "zoom+" ? 1.25 : 0.8,
                      {graph_bounds_.width / 2, graph_bounds_.height / 2});
    }
    else if (action == "fit")
    {
        tool_.fit({graph_bounds_.width, graph_bounds_.height});
    }
    else if (action.starts_with("route:"))
    {
        tool_.select({editor_flow::item_kind::transition, std::string{action.substr(6)}});
    }
    else if (action.starts_with("region:"))
    {
        tool_.select({editor_flow::item_kind::region, std::string{action.substr(7)}});
    }
    else if (action.starts_with("screen:"))
    {
        tool_.select({editor_flow::item_kind::screen, std::string{action.substr(7)}});
    }
    else
    {
        return false;
    }

    return true;
}
} // namespace atlas::editor
