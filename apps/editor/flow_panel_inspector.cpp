/** @file @brief Stable region, node and route inspectors with explicit asset and popup policies. */
#include "flow_panel.hpp"
#include "flow_values.hpp"
#include <algorithm>
#include <cctype>

namespace atlas::editor
{
namespace
{
/// @brief Read a declaration by ID and return owned values for an independent inspector edit.
template <class T> std::optional<T> find(const std::vector<T>& values, std::string_view id)
{
    const auto found = std::ranges::find(values, id, &T::id);
    if (found == values.end())
    {
        return {};
    }

    return *found;
}
} // namespace

/// @brief Organize independent graph declaration and UI-binding inspector sections.
void flow_panel::inspect(std::vector<control>& rows, const document_session& ui)
{
    const auto selection = tool_.selection();
    if (selection.empty())
    {
        rows.push_back({{}, {0, 0, 0, 0}, "Select a region, node or route."});
        return;
    }

    const auto& item = selection.front();
    switch (item.kind)
    {
        case editor_flow::item_kind::region:
            region_ = item.id;
            inspect_region(rows, item.id);
            break;
        case editor_flow::item_kind::screen:
            inspect_screen(rows, ui);
            break;
        case editor_flow::item_kind::transition:
            inspect_transition(rows, item.id);
            break;
        default:
            break;
    }
}

/// @brief Edit named submenu hosts and region ownership without rewriting identities.
void flow_panel::inspect_region(std::vector<control>& rows, const std::string& key)
{
    auto checked_region = find(document_.edit().current().graph.regions, key);
    if (!checked_region)
    {
        reject("Flow inspector item no longer exists");
        return;
    }

    const auto region = std::move(*checked_region);
    rows.push_back({{}, {0, 0, 0, 0}, "Region  " + key});
    field(rows, "region_initial", "Entry submenu/screen", region.initial,
          [this, id = key](std::string value)
          {
              auto checked_region = find(document_.edit().current().graph.regions, id);
              if (!checked_region)
              {
                  reject("Flow inspector item no longer exists");
                  return;
              }

              auto region = std::move(*checked_region);
              region.initial = std::move(value);
              tool_.update_region(std::move(region));
          });
    field(rows, "region_owner", "Owning menu (empty: root)", region.owner,
          [this, id = key](std::string value)
          {
              auto checked_region = find(document_.edit().current().graph.regions, id);
              if (!checked_region)
              {
                  reject("Flow inspector item no longer exists");
                  return;
              }

              auto region = std::move(*checked_region);
              region.owner = std::move(value);
              tool_.update_region(std::move(region));
          });
    field(rows, "region_host", "Submenu Area element", region.host,
          [this, id = key](std::string value)
          {
              auto checked_region = find(document_.edit().current().graph.regions, id);
              if (!checked_region)
              {
                  reject("Flow inspector item no longer exists");
                  return;
              }

              auto region = std::move(*checked_region);
              region.host = std::move(value);
              tool_.update_region(std::move(region));
          });
    operation(rows, region.remember ? "Remember tabs: on" : "Remember tabs: off", "region_remember",
              [this, id = key](const auto&)
              {
                  auto checked_region = find(document_.edit().current().graph.regions, id);
                  if (!checked_region)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  auto region = std::move(*checked_region);
                  region.remember = !region.remember;
                  tool_.update_region(std::move(region));
              });
    operation(rows, "Delete this region and owned content", "region_delete",
              [this, id = key](const auto&)
              {
                  tool_.select({editor_flow::item_kind::region, id});
                  tool_.erase_selection();
              });
}

/// @brief Edit typed node assets, popup overrides, focus and display captions.
void flow_panel::inspect_screen(std::vector<control>& rows, const document_session& ui)
{
    const auto& source = document_.edit().current();
    const auto selection = tool_.selection();
    if (!selection.empty() && selection.front().kind == editor_flow::item_kind::screen)
    {
        auto id = selection.front().id;
        auto checked_screen = find(source.graph.screens, id);
        if (!checked_screen)
        {
            reject("Flow inspector item no longer exists");
            return;
        }

        const auto screen = std::move(*checked_screen);
        region_ = screen.region;
        field(rows, "caption", "Caption", tool_.caption(selection.front()),
              [this, id](std::string value)
              {
                  tool_.rename({editor_flow::item_kind::screen, id}, std::move(value));
              });
        if (screen.asset.id == assets::asset_id{})
        {
            field(rows, "node_key", "Stable key", id,
                  [this, id](std::string value)
                  {
                      tool_.rekey_screen(id, std::move(value));
                  });
        }
        else
        {
            rows.push_back({{}, {0, 0, 0, 0}, "Stable key: " + id});
        }

        inspect_asset(rows, screen);
        field(rows, "node_region", "Region", screen.region,
              [this, id](std::string value)
              {
                  auto checked_screen = find(document_.edit().current().graph.screens, id);
                  if (!checked_screen)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  auto screen = std::move(*checked_screen);
                  screen.region = std::move(value);
                  tool_.update_screen(std::move(screen));
              });
        field(rows, "node_focus", "Initial focus", screen.focus,
              [this, id](std::string value)
              {
                  auto checked_screen = find(document_.edit().current().graph.screens, id);
                  if (!checked_screen)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  auto screen = std::move(*checked_screen);
                  screen.focus = std::move(value);
                  tool_.update_screen(std::move(screen));
              });
        if (screen.asset.type == assets::asset_type::popup)
        {
            inspect_popup(rows, screen);
        }

        button(rows, "Add history route", "history-route");
        for (const auto& route : tool_.routes(id))
        {
            button(rows,
                   tool_.caption({editor_flow::item_kind::transition, route.id}) + " / " +
                       std::string{editor_flow::operation_name(route.operation)},
                   "route:" + route.id);
        }

        inspect_events(rows, ui);
    }
}

/// @brief Search the region-compatible catalog in the selected node's Inspector.
void flow_panel::inspect_asset(std::vector<control>& rows, const ui_content::flow_screen& screen)
{
    operation(rows, std::string{assets::format_type(screen.asset.type)} + " screen asset",
              "asset_picker",
              [this](const auto&)
              {
                  asset_open_ = !asset_open_;
              });
    if (!repository_)
    {
        rows.push_back({{}, {0, 0, 0, 0}, "No project catalog"});
        return;
    }

    const auto& graph = document_.edit().current();
    if (std::ranges::find(graph.graph.regions, screen.region, &ui_content::flow_region::id) ==
        graph.graph.regions.end())
    {
        rows.push_back({{}, {0, 0, 0, 0}, "Assign this node to a region first"});
        return;
    }

    const auto choices = editor_flow::asset_choices(graph, screen.region,
                                                    repository_->snapshot().document().records);
    const auto attached =
        std::ranges::find(choices, screen.asset, &assets::asset_record::reference);
    if (!asset_open_)
    {
        rows.push_back(
            {{},
             {0, 0, 0, 0},
             attached == choices.end() ? "No screen asset selected" : attached->source.path});
        return;
    }

    field(rows, "asset_search", "Search assets", asset_query_,
          [this](std::string text)
          {
              asset_query_ = std::move(text);
          });
    const auto folded = [](std::string_view text)
    {
        std::string result{text};
        std::ranges::transform(result, result.begin(),
                               [](unsigned char ch)
                               {
                                   return static_cast<char>(std::tolower(ch));
                               });
        return result;
    };
    const auto query =
        folded(editing_ == "asset_search" ? text_.value() : std::string_view{asset_query_});
    std::size_t matches = 0;
    for (const auto& choice : choices)
    {
        const auto id = assets::format_id(choice.reference.id);
        const auto title =
            std::string{assets::format_type(choice.reference.type)} + "  " + choice.source.path;
        if (folded(title).find(query) == std::string::npos && id.find(query) == std::string::npos)
        {
            continue;
        }

        operation(rows, title, "asset_" + id,
                  [this, key = screen.id, asset = choice.reference](const auto&)
                  {
                      auto checked_node = find(document_.edit().current().graph.screens, key);
                      if (!checked_node)
                      {
                          reject("Flow inspector item no longer exists");
                          return;
                      }

                      auto node = std::move(*checked_node);
                      if (node.asset.type != asset.type)
                      {
                          node.popup = {};
                      }

                      node.asset = asset;
                      tool_.update_screen(std::move(node));
                      asset_open_ = false;
                      asset_query_.clear();
                      page_ = 0;
                  });
        ++matches;
    }

    if (matches == 0)
    {
        rows.push_back({{}, {0, 0, 0, 0}, "No compatible assets match"});
    }
}

/// @brief Keep outgoing routes, history policy and predicate decorators together.
void flow_panel::inspect_transition(std::vector<control>& rows, const std::string& key)
{
    using namespace editor_flow;
    auto id = key;
    auto checked_edge = find(document_.edit().current().graph.transitions, id);
    if (!checked_edge)
    {
        reject("Flow inspector item no longer exists");
        return;
    }

    const auto edge = std::move(*checked_edge);
    const auto label = std::ranges::find(document_.edit().current().layout,
                                         item_ref{item_kind::transition, id}, &item_layout::item);
    rows.push_back({{}, {0, 0, 0, 0}, "Route  " + tool_.caption({item_kind::transition, id})});
    rows.push_back({{}, {0, 0, 0, 0}, "From  " + tool_.caption({item_kind::screen, edge.from})});
    field(rows, "edge_caption", "Semantic label",
          label == document_.edit().current().layout.end() ? "" : label->label,
          [this, id](std::string value)
          {
              tool_.rename({item_kind::transition, id}, std::move(value));
          });
    if (targets_screen(edge.operation))
    {
        field(rows, "edge_to", "Destination key", edge.to,
              [this, id](std::string value)
              {
                  auto checked_route = find(document_.edit().current().graph.transitions, id);
                  if (!checked_route)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  auto route = std::move(*checked_route);
                  route.to = std::move(value);
                  tool_.update_transition(std::move(route));
              });
    }

    operation(rows, std::string{operation_name(edge.operation)}, "edge_operation",
              [this](const auto&)
              {
                  operation_open_ = !operation_open_;
              });
    if (operation_open_)
    {
        for (unsigned i = 0; i <= static_cast<unsigned>(ui_content::flow_operation::close_popup);
             ++i)
        {
            const auto choice = static_cast<ui_content::flow_operation>(i);
            operation(rows, std::string{operation_name(choice)}, "edge_op_" + std::to_string(i),
                      [this, id, choice](const auto&)
                      {
                          auto checked_route =
                              find(document_.edit().current().graph.transitions, id);
                          if (!checked_route)
                          {
                              reject("Flow inspector item no longer exists");
                              return;
                          }

                          auto route = std::move(*checked_route);
                          route.operation = choice;
                          if (!targets_screen(choice))
                          {
                              route.to.clear();
                          }

                          tool_.update_transition(std::move(route));
                          operation_open_ = false;
                          page_ = 0;
                      });
        }
    }

    operation(rows, edge.enabled ? "Route enabled" : "Route disabled", "edge_enabled",
              [this, id](const auto&)
              {
                  auto checked_route = find(document_.edit().current().graph.transitions, id);
                  if (!checked_route)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  auto route = std::move(*checked_route);
                  route.enabled = !route.enabled;
                  tool_.update_transition(std::move(route));
              });
    inspect_guard(rows, edge);
    inspect_conditions(rows, id);
    button(rows, "Delete route", "delete");
    rows.push_back({{}, {0, 0, 0, 0}, "Route ID: " + id});
}

/// @brief Edit the legacy typed parameter guard alongside callable conditions.
void flow_panel::inspect_guard(std::vector<control>& rows, const ui_content::flow_transition& edge)
{
    auto id = edge.id;
    field(rows, "guard_parameter", "Guard parameter", edge.guard ? edge.guard->parameter : "",
          [this, id](const std::string& value)
          {
              const auto& graph = document_.edit().current().graph;
              auto checked_route = find(graph.transitions, id);
              if (!checked_route)
              {
                  reject("Flow inspector item no longer exists");
                  return;
              }

              auto route = std::move(*checked_route);
              if (value.empty())
              {
                  route.guard.reset();
              }
              else
              {
                  auto checked_parameter = find(graph.parameters, value);
                  if (!checked_parameter)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  const auto parameter = std::move(*checked_parameter);
                  route.guard = ui_content::flow_guard{parameter.id, parameter.value};
              }

              tool_.update_transition(std::move(route));
          });
    if (edge.guard)
    {
        field(rows, "guard_value", "Guard equals", flow_value(edge.guard->equals),
              [this, id](const std::string& value)
              {
                  auto checked_route = find(document_.edit().current().graph.transitions, id);
                  if (!checked_route)
                  {
                      reject("Flow inspector item no longer exists");
                      return;
                  }

                  auto route = std::move(*checked_route);
                  if (!route.guard)
                  {
                      reject("Flow guard is no longer available");
                      return;
                  }

                  const auto parsed = parse_flow_value(route.guard->equals, value);
                  if (!parsed)
                  {
                      reject("Invalid guard value");
                      return;
                  }

                  route.guard->equals = *parsed;
                  tool_.update_transition(std::move(route));
              });
    }
}

/// @brief Display the inherited popup policy with individually editable overrides.
void flow_panel::inspect_popup(std::vector<control>& rows, const ui_content::flow_screen& screen)
{
    const auto& id = screen.id;
    const std::array names{"Modal", "Outside dismiss", "Back dismiss"};
    const std::array values{screen.popup.modal, screen.popup.dismiss_outside,
                            screen.popup.dismiss_back};
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        operation(
            rows,
            std::string{names[i]} + ": " + (values[i] ? (*values[i] ? "on" : "off") : "inherit"),
            "popup_" + std::to_string(i),
            [this, id, i](const auto&)
            {
                auto checked_screen = find(document_.edit().current().graph.screens, id);
                if (!checked_screen)
                {
                    reject("Flow inspector item no longer exists");
                    return;
                }

                auto screen = std::move(*checked_screen);
                std::array slots{&screen.popup.modal, &screen.popup.dismiss_outside,
                                 &screen.popup.dismiss_back};
                auto& slot = *slots[i];
                slot = !slot ? std::optional{true} : *slot ? std::optional{false} : std::nullopt;
                tool_.update_screen(std::move(screen));
            });
    }
}
} // namespace atlas::editor
