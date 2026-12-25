/** @file @brief Inspector input and staged material property commands. */
#include "editor_text_field.hpp"
#include "material_inspector.hpp"
#include <algorithm>
#include <charconv>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Parse a committed scalar with no trailing text.
std::optional<float> scalar_value(std::string_view text)
{
    float result = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
    {
        return {};
    }

    return result;
}
} // namespace

/// @brief Route commands and retain diagnostics in the material asset's panel.
std::optional<assets::asset_ref>
material_inspector::execute(std::string_view command, jobs::job_system& jobs,
                            const diagnostics::services& sinks,
                            const asset_repository::authored_publication& publish)
{
    if (command == "back")
    {
        close();
    }
    else if (command == "more")
    {
        ++page_;
    }
    else if (creation_)
    {
        if (command == "create")
        {
            return create(jobs, sinks);
        }

        if (command.starts_with("pick/"))
        {
            const auto parsed = assets::try_parse_id(command.substr(5));
            if (!parsed.has_value())
            {
                status_ = "Invalid shader";
                return {};
            }

            creation_->shader = assets::asset_ref{*parsed.value_if(), assets::asset_type::shader};
        }
    }
    else if (command == "save")
    {
        return save(publish);
    }
    else
    {
        edit(command, jobs, sinks);
    }

    return {};
}

/// @brief Apply validated picker choices or sparse changes to the selected asset.
void material_inspector::edit(std::string_view command, jobs::job_system& jobs,
                              const diagnostics::services& sinks)
{
    auto* selected = writable();
    if (!selected)
    {
        return;
    }

    auto& state = *selected;
    if (command == "undo" && !state.undo.empty())
    {
        state.current = std::move(state.undo.back());
        state.undo.pop_back();
        status_.clear();
    }
    else if (command == "shader" || command == "texture" || command == "cancel-picker")
    {
        picker_ = command == "shader"    ? picker::shader
                  : command == "texture" ? picker::texture
                                         : picker::none;
        query_.clear();
        replacement_.reset();
        field_.reset();
        page_ = 0;
    }
    else if (command == "replace" && replacement_)
    {
        apply(std::move(*replacement_));
        replacement_.reset();
        picker_ = picker::none;
    }
    else if (command.starts_with("pick/"))
    {
        const auto parsed = assets::try_parse_id(command.substr(5));
        if (!parsed.has_value())
        {
            status_ = "Invalid asset";
            return;
        }

        const auto id = *parsed.value_if();
        if (picker_ == picker::shader)
        {
            stage_shader({id, assets::asset_type::shader}, jobs, sinks);
        }
        else if (picker_ == picker::texture)
        {
            auto next = state.current;
            next.value.texture = assets::asset_ref{id, assets::asset_type::texture};
            if (!record(*next.value.texture))
            {
                status_ = "Texture unavailable";
                return;
            }

            apply(std::move(next));
            picker_ = picker::none;
        }
    }
    else if ((command == "apply-value" || command == "reset-value") && field_)
    {
        auto next = state.current;
        std::erase_if(next.value.parameters,
                      [&](const auto& entry)
                      {
                          return entry.slot == *field_;
                      });
        if (command == "apply-value")
        {
            const auto value = scalar_value(scalar_.value());
            if (!value || !ui::valid_material_slot(next.value.kind, *field_, *value))
            {
                status_ = "Value is outside the material input range";
                return;
            }

            next.value.parameters.push_back({*field_, *value});
        }

        apply(std::move(next));
        field_.reset();
    }
    else if (command == "clear-texture" && state.current.value.texture)
    {
        if (selected_ && !state.current.parent && !repository_.dependents(*selected_).empty())
        {
            status_ = "A referenced sampled material must retain its texture";
            return;
        }

        auto next = state.current;
        next.value.texture.reset();
        apply(std::move(next));
    }
    else if (command.starts_with("field/"))
    {
        open_scalar(command, state);
    }
}

/// @brief Edit only the text entry corresponding to the current focus.
bool material_inspector::input(std::span<const input::event> events, std::string_view field)
{
    auto* entry = field == "material-query"               ? &query_
                  : field == "material-scalar" && field_  ? &scalar_
                  : field == "material-name" && creation_ ? &creation_->name
                                                          : nullptr;
    if (!entry)
    {
        return false;
    }

    bool changed = false;
    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::text_input)
        {
            changed |= entry->append(event.control);
        }
        else if (event.kind == input::event_kind::control_changed &&
                 event.device.kind == input::device_kind::keyboard && event.value.x > 0 &&
                 event.control == static_cast<unsigned>(input::key::backspace))
        {
            entry->backspace();
            changed = true;
        }
    }

    if (entry == &query_ && changed)
    {
        page_ = 0;
    }

    return changed;
}

/// @brief Resolve a material input and verify its current scalar before editing.
void material_inspector::open_scalar(std::string_view command, const asset_state& state)
{
    unsigned value = 0;
    const auto text = command.substr(6);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
        value > static_cast<unsigned>(ui::property::material_union))
    {
        status_ = "Unknown material input";
        return;
    }

    const auto field = static_cast<ui::property>(value);
    if (!ui::valid_material_slot(state.current.value.kind, field, 0.F))
    {
        status_ = "Input is outside the material ABI";
        return;
    }

    auto values = state.current.resolved();
    const auto* slot = values ? ui::try_material_value(*values, field) : nullptr;
    if (!slot)
    {
        status_ = "Unknown material input";
        return;
    }

    if (!admit_field(scalar_.begin(std::to_string(*slot)), status_))
    {
        return;
    }

    scalar_.select_all();
    field_ = field;
}
} // namespace atlas::editor
