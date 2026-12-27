/** @file @brief Inspect ordered protocol parameters and keyed collection records. */
#include "flow_values.hpp"
#include "view_model_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
/// @brief Display names in scalar type order.
constexpr std::array types{"Boolean", "Integer", "Number", "Text"};

/// @brief Position an Inspector line inside its dock.
ui::layout_rect line(ui::layout_rect bounds, std::size_t index)
{
    return {bounds.x, bounds.y + static_cast<float>(index) * 26.F, bounds.width, 23.F};
}
} // namespace

/// @brief Inspect and edit ordered parameter declarations.
void view_model_panel::signal_fields(panel_plan& plan, ui::layout_rect bounds)
{
    if (bounds.height < 77.F)
    {
        return;
    }

    const auto signal = [this](auto& source) -> auto&
    {
        return (tab_ == tab::actions ? source.actions : source.events).at(row_);
    };
    const auto& selected = signal(definition());
    field(plan, line(bounds, 0), "Name", selected.name, "signal-name",
          [this, signal](auto name)
          {
              change(
                  [&](auto& source)
                  {
                      signal(source).name = name;
                  });
          });
    command(
        plan, line(bounds, 1), "Append parameter", "add-parameter",
        [this, signal]
        {
            change(
                [&](auto& source)
                {
                    auto& values = signal(source).parameters;
                    for (std::size_t index = 1;; ++index)
                    {
                        auto name = "arg_" + std::to_string(index);
                        if (std::ranges::find(values, name, &mvvm::parameter_definition::name) ==
                            values.end())
                        {
                            values.push_back({std::move(name), mvvm::value_type::boolean});
                            break;
                        }
                    }
                });
            member_ = signal(definition()).parameters.size() - 1;
        });
    if (selected.parameters.empty() || bounds.height < 156.F)
    {
        return;
    }

    member_ = std::min(member_, selected.parameters.size() - 1);
    const auto& parameter = selected.parameters[member_];
    const auto info = "Parameter " + std::to_string(member_ + 1) + " of " +
                      std::to_string(selected.parameters.size());
    command(plan, line(bounds, 2), info + " | Next", "next-parameter",
            [this, signal]
            {
                member_ = (member_ + 1) % signal(definition()).parameters.size();
                editing_.clear();
            });
    field(plan, line(bounds, 3), "Name", parameter.name, "parameter-name",
          [this, signal](auto name)
          {
              change(
                  [&](auto& source)
                  {
                      signal(source).parameters.at(member_).name = name;
                  });
          });
    command(plan, line(bounds, 4),
            std::string{"Type | "} + types[static_cast<std::size_t>(parameter.type)],
            "parameter-type",
            [this, signal]
            {
                change(
                    [&](auto& source)
                    {
                        auto& type = signal(source).parameters.at(member_).type;
                        type = static_cast<mvvm::value_type>((static_cast<std::size_t>(type) + 1) %
                                                             types.size());
                    });
            });
    command(plan, line(bounds, 5), "Remove parameter", "remove-parameter",
            [this, signal]
            {
                change(
                    [&](auto& source)
                    {
                        auto& values = signal(source).parameters;
                        values.erase(values.begin() + static_cast<std::ptrdiff_t>(member_));
                    });
                member_ = 0;
                editing_.clear();
            });
}

/// @brief Inspect collection item Fields and initial keyed records.
void view_model_panel::collection_fields(panel_plan& plan, ui::layout_rect bounds)
{
    if (bounds.height < 156.F)
    {
        return;
    }

    const auto collection = [this](auto& source) -> auto&
    {
        return source.collections.at(row_);
    };
    const auto& selected = collection(definition());
    field(plan, line(bounds, 0), "Collection", selected.name, "collection-name",
          [this, collection](auto value)
          {
              change(
                  [&](auto& source)
                  {
                      collection(source).name = value;
                  });
          });
    command(
        plan, line(bounds, 1), "Append item Field", "add-item-field",
        [this, collection]
        {
            change(
                [&](auto& source)
                {
                    auto& target = collection(source);
                    for (std::size_t index = 1;; ++index)
                    {
                        auto name = "value_" + std::to_string(index);
                        if (std::ranges::find(target.fields, name, &mvvm::field_definition::name) ==
                            target.fields.end())
                        {
                            target.fields.push_back({std::move(name), false});
                            break;
                        }
                    }

                    for (auto& item : target.items)
                    {
                        item.fields.emplace_back(false);
                    }
                });
            member_ = collection(definition()).fields.size() - 1;
        });
    if (selected.fields.empty())
    {
        return;
    }

    member_ = std::min(member_, selected.fields.size() - 1);
    command(plan, line(bounds, 2), "Item Field | " + selected.fields[member_].name,
            "next-item-field",
            [this, collection]
            {
                member_ = (member_ + 1) % collection(definition()).fields.size();
                editing_.clear();
            });
    scalar_fields(plan, {bounds.x, bounds.y + 78.F, bounds.width, bounds.height - 78.F}, true);
    const auto records =
        ui::layout_rect{bounds.x, bounds.y + 156.F, bounds.width, bounds.height - 156.F};
    collection_records(plan, records);
}

/// @brief Edit the complete ordered values of the selected initial keyed record.
void view_model_panel::collection_records(panel_plan& plan, ui::layout_rect bounds)
{
    const auto collection = [this](auto& source) -> auto&
    {
        return source.collections.at(row_);
    };
    const auto& selected = collection(definition());
    if (bounds.height < 78.F)
    {
        return;
    }

    command(plan, line(bounds, 0), "Append initial record", "add-record",
            [this, collection]
            {
                change(
                    [&](auto& source)
                    {
                        auto& target = collection(source);
                        mvvm::item_record record{1};
                        while (std::ranges::find(target.items, record.key,
                                                 &mvvm::item_record::key) != target.items.end())
                        {
                            ++record.key;
                        }

                        for (const auto& declaration : target.fields)
                        {
                            record.fields.push_back(declaration.initial);
                        }

                        target.items.push_back(std::move(record));
                    });
                record_ = collection(definition()).items.size() - 1;
            });
    if (selected.items.empty())
    {
        return;
    }

    record_ = std::min(record_, selected.items.size() - 1);
    const auto& item = selected.items[record_];
    command(plan, line(bounds, 1), "Record " + std::to_string(item.key) + " | Next", "next-record",
            [this, collection]
            {
                record_ = (record_ + 1) % collection(definition()).items.size();
                editing_.clear();
            });
    field(plan, line(bounds, 2), "Record value", flow_value(item.fields[member_]), "item-value",
          [this, collection](auto text)
          {
              change(
                  [&](auto& source)
                  {
                      auto& value = collection(source).items.at(record_).fields.at(member_);
                      auto parsed = parse_flow_value(value, text);
                      if (!parsed)
                      {
                          status_ = "Invalid field value";
                          return;
                      }

                      value = std::move(*parsed);
                  });
          });
    if (bounds.height >= 104.F)
    {
        command(plan, line(bounds, 3), "Remove initial record", "remove-record",
                [this, collection]
                {
                    change(
                        [&](auto& source)
                        {
                            auto& items = collection(source).items;
                            items.erase(items.begin() + static_cast<std::ptrdiff_t>(record_));
                        });
                    record_ = 0;
                    editing_.clear();
                });
    }
}
} // namespace atlas::editor
