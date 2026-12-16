/** @file @brief Typed declaration tables and inspectors. */
#include "flow_values.hpp"
#include "view_model_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Display names in scalar variant order.
constexpr std::array types{"Boolean", "Integer", "Number", "Text"};
/// @brief Declaration namespaces and reference report.
constexpr std::array tabs{"Fields", "Actions", "Events", "Collections", "References"};
/// @brief Transparent report text color.
constexpr std::array<float, 4> clear{0, 0, 0, 0};

/// @brief Default values keep the scalar alternative explicit when changing declaration type.
mvvm::value default_value(std::size_t type)
{
    static const std::array<mvvm::value, 4> values{false, std::int64_t{0}, 0.0, std::string{}};
    return values.at(type);
}

/// @brief Rotate through the closed scalar vocabulary.
std::size_t next_type(mvvm::value_type type)
{
    return (static_cast<std::size_t>(type) + 1) % types.size();
}

/// @brief Generate a valid default without claiming a user-defined declaration name.
std::string unique_name(const auto& values, std::string_view stem)
{
    for (std::size_t index = 1;; ++index)
    {
        auto name = std::string{stem} + "_" + std::to_string(index);
        if (std::ranges::find(values, name, &std::remove_cvref_t<decltype(values.front())>::name) ==
            values.end())
        {
            return name;
        }
    }
}

/// @brief Place successive inspector rows inside their reserved dock.
ui::layout_rect row(ui::layout_rect bounds, std::size_t index)
{
    return {bounds.x, bounds.y + static_cast<float>(index) * 26.F, bounds.width, 23.F};
}
} // namespace

/// @brief Add one uniquely named declaration to the active namespace.
void view_model_panel::add_declaration()
{
    change(
        [&](auto& source)
        {
            switch (tab_)
            {
                case tab::fields:
                    source.fields.push_back({unique_name(source.fields, "field"), false});
                    break;
                case tab::actions:
                    source.actions.push_back({unique_name(source.actions, "action")});
                    break;
                case tab::events:
                    source.events.push_back({unique_name(source.events, "event")});
                    break;
                case tab::collections:
                    source.collections.push_back(
                        {unique_name(source.collections, "collection"), {{"value", false}}});
                    break;
                case tab::references:
                    break;
            }
        });
}

/// @brief Remove the selected declaration from the private schema candidate.
void view_model_panel::remove_declaration()
{
    change(
        [&](auto& source)
        {
            const auto remove = [index = row_](auto& values)
            {
                values.erase(values.begin() + static_cast<std::ptrdiff_t>(index));
            };
            switch (tab_)
            {
                case tab::fields:
                    remove(source.fields);
                    break;
                case tab::actions:
                    remove(source.actions);
                    break;
                case tab::events:
                    remove(source.events);
                    break;
                case tab::collections:
                    remove(source.collections);
                    break;
                case tab::references:
                    break;
            }
        });
    reset_selection();
}

/// @brief Arrange the current declaration table and its Inspector.
void view_model_panel::declarations(panel_plan& plan, ui::layout_rect table,
                                    ui::layout_rect inspector, const document_session& widget)
{
    const auto width = (table.width - 16.F) / static_cast<float>(tabs.size());
    for (std::size_t index = 0; index < tabs.size(); ++index)
    {
        command(plan, {table.x + (width + 4.F) * static_cast<float>(index), table.y, width, 23},
                tabs[index], "tab:" + std::to_string(index),
                [this, index]
                {
                    tab_ = static_cast<tab>(index);
                    reset_selection();
                });
        plan.controls.back().selected = static_cast<std::size_t>(tab_) == index;
    }

    const auto available = static_cast<std::size_t>(std::max(0.F, table.height / 26.F - 2.F));
    if (available == 0)
    {
        return;
    }

    const auto& source = definition();
    if (tab_ == tab::references)
    {
        const auto ref = drafts_[active_].reference;
        if (!ref)
        {
            plan.controls.push_back({row(table, 1), clear, "Save the definition to attach it"});
            return;
        }

        std::size_t index = 1;
        for (const auto& context : widget.document().models)
        {
            if (context.source != *ref)
            {
                continue;
            }

            for (const auto& node : widget.document().elements)
            {
                for (const auto& binding : node.properties)
                {
                    if (binding.model == context.name && index <= available)
                    {
                        plan.controls.push_back(
                            {row(table, index++), clear,
                             node.id + "." +
                                 std::string{ui::property_name(binding.binding.target)} +
                                 " receives " + context.name + "." + binding.binding.source});
                    }
                }
            }

            if (const auto& behavior = widget.document().script)
            {
                for (const auto& route : behavior->events)
                {
                    if (route.model == context.name && index <= available)
                    {
                        const auto event = std::ranges::find(source.events, route.event,
                                                             &mvvm::signal_definition::name);
                        const std::string state =
                            event == source.events.end() ? " | Missing Event" : "";
                        plan.controls.push_back(
                            {row(table, index++), clear,
                             context.name + "." + route.event + " → " + route.handler + state});
                    }
                }
            }
        }

        for (const auto& dependent : repository_.dependents(*ref))
        {
            if (index <= available)
            {
                plan.controls.push_back(
                    {row(table, index++), clear, assets::format_id(dependent.id)});
            }
        }

        if (index == 1)
        {
            plan.controls.push_back(
                {row(table, 1), clear, "No bindings or Event routes in the active widget"});
        }

        return;
    }

    const auto append = [&](const auto& entries, auto caption)
    {
        command(plan, {table.x, table.y + 26.F, table.width / 2.F - 2.F, 23}, "Add declaration",
                "add",
                [this]
                {
                    add_declaration();
                });
        command(
            plan, {table.x + table.width / 2.F + 2.F, table.y + 26.F, table.width / 2.F - 2.F, 23},
            "Remove declaration", "remove",
            [this]
            {
                remove_declaration();
            },
            !entries.empty());
        if (entries.empty())
        {
            return;
        }

        row_ = std::min(row_, entries.size() - 1);
        const auto page_capacity = std::max(std::size_t{1}, available - 1);
        const auto first = row_ / page_capacity * page_capacity;
        for (auto index = first; index < std::min(entries.size(), first + page_capacity); ++index)
        {
            command(plan, row(table, index - first + 2), caption(entries[index]),
                    "row:" + std::to_string(index),
                    [this, index]
                    {
                        reset_selection();
                        row_ = index;
                    });
            plan.controls.back().selected = row_ == index;
        }

        if (entries.size() > page_capacity)
        {
            command(plan, row(table, page_capacity + 2), "Next declarations", "page",
                    [this, next = first + page_capacity, size = entries.size()]
                    {
                        reset_selection();
                        row_ = next < size ? next : 0;
                    });
        }
    };

    const auto name = [](const auto& entry)
    {
        return entry.name;
    };
    switch (tab_)
    {
        case tab::fields:
            append(source.fields,
                   [](const auto& field)
                   {
                       return field.name + " | " + types[field.initial.index()] + " | " +
                              flow_value(field.initial);
                   });
            if (!source.fields.empty())
            {
                scalar_fields(plan, inspector);
            }
            break;
        case tab::actions:
        case tab::events:
        {
            const auto& signals = tab_ == tab::actions ? source.actions : source.events;
            append(signals, name);
            if (!signals.empty())
            {
                signal_fields(plan, inspector);
            }

            break;
        }
        case tab::collections:
            append(source.collections, name);
            if (!source.collections.empty())
            {
                collection_fields(plan, inspector);
            }
            break;
        case tab::references:
            break;
    }
}

/// @brief Edit a scalar name, exact type and authored default.
void view_model_panel::scalar_fields(panel_plan& plan, ui::layout_rect bounds, bool collection)
{
    if (bounds.height < 77.F)
    {
        return;
    }

    const auto select = [this, collection](auto& source) -> auto&
    {
        return collection ? source.collections.at(row_).fields.at(member_) : source.fields.at(row_);
    };
    const auto& value = select(definition());
    field(plan, row(bounds, 0), "Name", value.name, "field-name",
          [this, select](auto name)
          {
              change(
                  [&](auto& source)
                  {
                      select(source).name = name;
                  });
          });
    command(plan, row(bounds, 1), std::string{"Type | "} + types[value.initial.index()],
            "field-type",
            [this, select, collection]
            {
                change(
                    [&](auto& source)
                    {
                        auto& initial = select(source).initial;
                        if (collection && !source.collections[row_].items.empty())
                        {
                            throw std::invalid_argument("Remove or migrate the initial records "
                                                        "before changing an item Field type");
                        }

                        initial = default_value(next_type(mvvm::type_of(initial)));
                    });
            });
    field(plan, row(bounds, 2), "Default", flow_value(value.initial), "field-default",
          [this, select](auto text)
          {
              change(
                  [&](auto& source)
                  {
                      auto& initial = select(source).initial;
                      initial = parse_flow_value(initial, text);
                  });
          });
}
} // namespace atlas::editor
