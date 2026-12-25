/** @file @brief Validated palette draft editing and explicit save/selection commands. */
#include "editor_text_field.hpp"
#include "palette_panel.hpp"
#include <algorithm>

namespace atlas::editor
{
/// @brief Errors are visible and leave the editor alive with its last valid draft or preview.
void palette_panel::execute(std::string_view command)
{
    try
    {
        action(command);
    }
    catch (const std::exception& error)
    {
        diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.palette", error.what());
        status_ = error.what();
    }
}

/// @brief Decode only the bounded vocabulary produced by this inspector.
void palette_panel::action(std::string_view command)
{
    if (command == "toggle")
    {
        visible = !visible;
        editing_.clear();
        return;
    }

    if (command == "page")
    {
        ++page_;
        return;
    }

    if (command == "none")
    {
        return;
    }

    if (command == "browse")
    {
        browser_ = true;
        page_ = 0;
        editing_.clear();
        return;
    }

    if (command == "new")
    {
        model_.create();
        browser_ = false;
        key_ = page_ = 0;
        editing_.clear();
        return;
    }

    if (command.starts_with("open:"))
    {
        model_.open({assets::parse_id(command.substr(5)), assets::asset_type::palette});
        browser_ = false;
        key_ = page_ = 0;
        editing_.clear();
        return;
    }

    if (command == "save")
    {
        if (!editing_.empty())
        {
            commit_field();
        }

        model_.save(name_);
        status_ = "Palette saved; Use applies it to previews";
        return;
    }

    if (command == "use")
    {
        model_.use();
        status_ = "Project previews use the saved palette";
        return;
    }

    edit(command);
}

/// @brief Edit only the staged definition; source and runtime publication remain separate commands.
void palette_panel::edit(std::string_view command)
{
    const auto& colors = model_.definition().colors;
    key_ = std::min(key_, colors.size() - 1);
    if (command == "next")
    {
        key_ = (key_ + 1) % colors.size();
        editing_.clear();
        return;
    }

    if (command.starts_with("edit:"))
    {
        const auto field = command.substr(5);
        std::string value;
        if (field == "name")
        {
            value = name_;
        }
        else if (field == "contract")
        {
            value = model_.definition().contract;
        }
        else if (field == "key")
        {
            value = colors[key_].key;
        }
        else if (field == "color")
        {
            value = ui_content::format_color(colors[key_].value);
        }
        else
        {
            throw std::invalid_argument("Unknown palette field");
        }

        if (!admit_field(text_.begin(value), status_))
        {
            return;
        }

        editing_ = field;
        return;
    }

    auto candidate = model_.definition();
    if (command == "add")
    {
        std::string key = "color";
        for (std::size_t suffix = 0; std::ranges::any_of(candidate.colors,
                                                         [&](const auto& c)
                                                         {
                                                             return c.key == key;
                                                         });
             ++suffix)
        {
            key = "color_" + std::to_string(suffix);
        }

        candidate.colors.push_back({key, {1, 1, 1, 1}});
    }
    else if (command == "remove")
    {
        candidate.colors.erase(candidate.colors.begin() + static_cast<std::ptrdiff_t>(key_));
    }
    else
    {
        throw std::invalid_argument("Unknown palette command");
    }

    model_.replace(std::move(candidate));
    key_ = std::min(key_, model_.definition().colors.size() - 1);
    editing_.clear();
}

/// @brief Normalize through the shared compiler; duplicate names never partially edit a contract.
void palette_panel::commit_field()
{
    if (editing_ == "name")
    {
        if (!ui::valid_palette_key(text_.value()))
        {
            throw std::invalid_argument("Invalid palette filename identifier");
        }

        name_ = text_.value();
    }
    else
    {
        auto candidate = model_.definition();
        if (editing_ == "contract")
        {
            candidate.contract = text_.value();
        }
        else if (editing_ == "key")
        {
            candidate.colors.at(key_).key = text_.value();
        }
        else if (editing_ == "color")
        {
            candidate.colors.at(key_).value = ui_content::parse_color(text_.value());
        }
        else
        {
            throw std::logic_error("No palette field is being edited");
        }

        model_.replace(std::move(candidate));
    }

    editing_.clear();
    status_ = "Draft updated; Save then Use for previews";
}

/// @brief Draft input consumes keyboard shortcuts until Enter, Escape or loss of focus.
bool palette_panel::input(std::span<const input::event> events)
{
    if (editing_.empty() || !visible)
    {
        return false;
    }

    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::focus_lost ||
            event.kind == input::event_kind::source_reset)
        {
            editing_.clear();
        }
        else if (event.kind == input::event_kind::text_input)
        {
            (void)text_.append(static_cast<char32_t>(event.control));
        }
        else if (event.device.kind == input::device_kind::keyboard &&
                 event.kind == input::event_kind::control_changed && event.value.x != 0)
        {
            if (event.control == 8)
            {
                text_.backspace();
            }
            else if (event.control == 27)
            {
                editing_.clear();
            }
            else if (event.control == 13)
            {
                try
                {
                    commit_field();
                }
                catch (const std::exception& error)
                {
                    diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.palette",
                                       error.what());
                    status_ = error.what();
                }
            }
        }
    }

    return true;
}
} // namespace atlas::editor
