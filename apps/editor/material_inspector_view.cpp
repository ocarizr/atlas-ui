/** @file @brief Dock controls and an isolated UI-quad material preview. */
#include "material_inspector.hpp"
#include <algorithm>
#include <format>

namespace atlas::editor
{
namespace
{
constexpr float row_height = 25.F;                                ///< Uniform dock rows.
constexpr std::array<float, 4> surface{0.14F, 0.21F, 0.30F, 1.F}; ///< Interactive background.

/// @brief Append one bounded material control.
void control_at(panel_plan& plan, ui::layout_rect rect, std::string label,
                const std::string& command = {}, bool enabled = true)
{
    const auto kind = command.empty()                ? control_kind::none
                      : command.starts_with("text/") ? control_kind::assets_search
                                                     : control_kind::assets_content;
    auto target = kind == control_kind::assets_search ? command.substr(5) : "material/" + command;
    plan.controls.push_back({.bounds = rect,
                             .color = command.empty() ? std::array<float, 4>{} : surface,
                             .label = std::move(label),
                             .action = {kind, kind == control_kind::none ? "" : std::move(target)},
                             .enabled = enabled});
}

/// @brief Generate one untransformed UI quad with normalized image coordinates.
ui::paint_quad quad(ui::layout_rect bounds, std::array<float, 4> color)
{
    ui::paint_quad result{};
    result.bounds = result.clip = bounds;
    constexpr std::array<ui::layout_point, 6> uv{{{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}}};
    for (std::size_t index = 0; index < uv.size(); ++index)
    {
        const auto corner = uv.at(index);
        result.vertices.at(index) = {
            {bounds.x + corner.x * bounds.width, bounds.y + corner.y * bounds.height},
            corner,
            color};
    }

    return result;
}
} // namespace

/// @brief Keep the name and shader picker reachable from the compact Inspector.
void material_inspector::append_creation(panel_plan& plan, ui::layout_rect bounds) const
{
    if (!creation_ || bounds.height < 125.F)
    {
        return;
    }

    const auto& form = *creation_;
    control_at(plan, {bounds.x, bounds.y, bounds.width, 23},
               status_.empty() ? "Destination: material/" + form.folder : status_);
    const float half = bounds.width / 2;
    control_at(plan, {bounds.x, bounds.y + 25, bounds.width, 23},
               "Material name: " + std::string{form.name.value()}, "text/material-name");
    control_at(plan, {bounds.x, bounds.y + 50, half, 23}, "Cancel", "back");
    control_at(plan, {bounds.x + half, bounds.y + 50, half, 23}, "Create", "create",
               form.shader.has_value() && !form.name.value().empty());
    append_picker(plan, bounds, 75, assets::asset_type::shader);
}

/// @brief List a bounded page of registered inputs.
void material_inspector::append_picker(panel_plan& plan, ui::layout_rect bounds, float top,
                                       assets::asset_type type) const
{
    if (bounds.height < top + row_height)
    {
        return;
    }

    const auto shaders = type == assets::asset_type::shader;
    const float query_width = bounds.width - 78;
    control_at(plan, {bounds.x, bounds.y + top, query_width, 23},
               (shaders ? "Find shader: " : "Find texture: ") + std::string{query_.value()},
               "text/material-query");
    const auto matches = choices(type);
    const auto rows = std::max(1.F, (bounds.height - top - row_height) / row_height);
    const auto per_page = static_cast<std::size_t>(rows);
    const auto pages = std::max(std::size_t{1}, (matches.size() + per_page - 1) / per_page);
    control_at(plan, {bounds.x + query_width, bounds.y + top, 78, 23}, "More", "more", pages > 1);
    top += row_height;
    const auto begin = (page_ % pages) * per_page;
    for (auto index = begin; index < std::min(matches.size(), begin + per_page); ++index)
    {
        const auto& match = matches.at(index);
        const auto selected = creation_ && creation_->shader == match.record.reference;
        control_at(plan, {bounds.x, bounds.y + top, bounds.width, 23},
                   (selected ? "[x] " : "") + match.record.source.path,
                   "pick/" + assets::format_id(match.record.reference.id), !match.missing);
        top += row_height;
    }
}

/// @brief Show ownership, dirty state, validation and editable values.
void material_inspector::append(panel_plan& plan, ui::layout_rect bounds) const
{
    if (bounds.width < 148 || bounds.height < 110)
    {
        return;
    }

    const auto* state = current();
    const auto dirty = state && state->current.xml() != state->saved;
    const auto ownership =
        state && state->current.parent ? "Material override | " : "Shared material | ";
    control_at(plan, {bounds.x, bounds.y, bounds.width - 65, 23},
               ownership + title_ + (dirty ? " *" : ""));
    control_at(plan, {bounds.x + bounds.width - 63, bounds.y, 63, 23}, "Back", "back");
    if (!state)
    {
        control_at(plan, {bounds.x, bounds.y + 25, bounds.width, 23}, status_);
        return;
    }

    const auto width = bounds.width / 3;
    control_at(plan, {bounds.x, bounds.y + 25, width, 23}, "Save", "save", dirty);
    control_at(plan, {bounds.x + width, bounds.y + 25, width, 23}, "Undo", "undo",
               !state->undo.empty());
    const auto changing = picker_ != picker::none;
    control_at(plan, {bounds.x + width * 2, bounds.y + 25, width, 23},
               changing ? "Cancel" : "Shader", changing ? "cancel-picker" : "shader",
               changing || !state->current.parent);
    auto source = status_;
    const auto path = [this](assets::asset_ref ref)
    {
        const auto* entry = record(ref);
        return entry ? entry->source.path : std::string{"Source unavailable"};
    };
    if (source.empty())
    {
        source = state->current.parent         ? "Template: " + path(*state->current.parent)
                 : state->current.value.shader ? path(*state->current.value.shader)
                                               : "Built-in shader";
    }

    constexpr float source_width = 100.F;
    const bool has_source = state->current.value.shader && repository_.project_layout();
    control_at(plan,
               {bounds.x, bounds.y + 50, bounds.width - (has_source ? source_width : 0.F), 23},
               std::move(source));
    if (has_source)
    {
        control_at(plan, {bounds.x + bounds.width - source_width, bounds.y + 50, source_width, 23},
                   "Open source", "open-source");
    }

    if (picker_ == picker::shader || picker_ == picker::texture)
    {
        append_picker(plan, bounds, 75,
                      picker_ == picker::shader ? assets::asset_type::shader
                                                : assets::asset_type::texture);
    }
    else if (picker_ == picker::migration && replacement_)
    {
        const auto retained = replacement_->value.parameters.size();
        const auto removed = state->current.value.parameters.size() - retained;
        control_at(plan, {bounds.x, bounds.y + 75, bounds.width, 23},
                   "Keep " + std::to_string(retained) + ", remove " + std::to_string(removed) +
                       " assignments");
        control_at(plan, {bounds.x, bounds.y + 100, bounds.width, 23}, "Replace shader", "replace");
        float row = 125;
        if (state->current.texture() && !replacement_->texture())
        {
            control_at(plan, {bounds.x, bounds.y + row, bounds.width, 23}, "Remove texture");
            row += row_height;
        }
        else if (replacement_->value.kind == ui::material_kind::texture && !replacement_->texture())
        {
            control_at(plan, {bounds.x, bounds.y + row, bounds.width, 23}, "Required: Texture");
            row += row_height;
        }

        for (const auto& old : state->current.value.parameters)
        {
            if (row + 23 <= bounds.height &&
                std::ranges::find(replacement_->value.parameters, old.slot,
                                  &ui::material_override::slot) ==
                    replacement_->value.parameters.end())
            {
                control_at(plan, {bounds.x, bounds.y + row, bounds.width, 23},
                           std::string{"Remove "} + ui::material_slot_name(old.slot));
                row += row_height;
            }
        }
    }
    else
    {
        append_parameters(plan, bounds, *state);
    }
}

/// @brief Compose the current page of compatible material inputs.
void material_inspector::append_parameters(panel_plan& plan, ui::layout_rect bounds,
                                           const asset_state& state) const
{
    const auto preview_height = std::clamp(bounds.height * 0.20F, 72.F, 136.F);
    const auto& material = state.current.value;
    float top = 75;
    if (material.kind == ui::material_kind::texture)
    {
        const auto texture = state.current.texture();
        const auto* entry = texture ? record(*texture) : nullptr;
        const auto label =
            entry ? (material.texture ? "Texture: " : "Default texture: ") + entry->source.path
                  : "Texture: Unassigned (required)";
        control_at(plan, {bounds.x, bounds.y + top, bounds.width - 65, 23}, label, "texture");
        control_at(plan, {bounds.x + bounds.width - 65, bounds.y + top, 65, 23}, "Reset",
                   "clear-texture", material.texture.has_value());
        top += row_height;
    }

    if (field_)
    {
        control_at(plan, {bounds.x, bounds.y + top, bounds.width - 126, 23},
                   "Value: " + std::string{scalar_.value()}, "text/material-scalar");
        control_at(plan, {bounds.x + bounds.width - 124, bounds.y + top, 60, 23}, "Apply",
                   "apply-value");
        control_at(plan, {bounds.x + bounds.width - 62, bounds.y + top, 62, 23}, "Reset",
                   "reset-value");
        top += row_height;
    }

    const bool preview = bounds.height >= top + 2 * row_height + preview_height;
    const auto bottom = bounds.height - (preview ? preview_height : 0);
    if (bottom < top + row_height)
    {
        return;
    }

    auto fields = state.current.shader.fields;
    for (auto i = static_cast<unsigned>(ui::property::material_red);
         i <= static_cast<unsigned>(ui::property::material_union); ++i)
    {
        const auto slot = static_cast<ui::property>(i);
        if (ui::valid_material_slot(material.kind, slot, 0.F) &&
            (slot <= ui::property::material_alpha || !state.current.shader.source))
        {
            fields.push_back({slot, ui::material_slot_name(slot)});
        }
    }

    const auto per_page =
        static_cast<std::size_t>(std::max(1.F, (bottom - top - row_height) / row_height));
    const auto pages = std::max(std::size_t{1}, (fields.size() + per_page - 1) / per_page);
    control_at(plan, {bounds.x, bounds.y + top, bounds.width, 23}, "More inputs", "more",
               pages > 1);
    top += row_height;
    const auto begin = (page_ % pages) * per_page;
    auto values = state.current.resolved();
    for (auto index = begin; index < std::min(begin + per_page, fields.size()); ++index)
    {
        const auto& [slot, name] = fields.at(index);
        const auto* value = values ? ui::try_material_value(*values, slot) : nullptr;
        if (!value)
        {
            continue;
        }

        const auto assigned =
            std::ranges::find(material.parameters, slot, &ui::material_override::slot) !=
            material.parameters.end();
        control_at(plan, {bounds.x, bounds.y + top, bounds.width, 23},
                   name + (assigned ? " | Assigned " : " | Default ") +
                       std::format("{:.6g}", *value),
                   "field/" + std::to_string(static_cast<unsigned>(slot)));
        top += row_height;
    }

    if (preview)
    {
        append_preview(plan, {bounds.x, bounds.y + bottom, bounds.width, preview_height},
                       state.current);
    }
}

/// @brief Build a checkerboard and one lit UI quad from the staged material.
void material_inspector::append_preview(panel_plan& plan, ui::layout_rect bounds,
                                        const edit_state& state) const
{
    const auto& value = state.value;
    const auto pixels =
        image_revision_ && state.texture() == image_revision_->first ? pixels_ : nullptr;
    control_at(plan, {bounds.x, bounds.y, bounds.width, 22},
               value.kind == ui::material_kind::shape || pixels ? "UI quad preview"
               : !state.texture() ? "Preview incomplete: assign a texture"
               : image_failed_    ? "Texture preview failed"
                                  : "Loading texture...");
    if (value.kind == ui::material_kind::texture && !pixels)
    {
        return;
    }

    bounds.y += 23;
    bounds.height -= 23;
    const auto preview_width = std::min(bounds.width, bounds.height * 4.F);
    bounds.x += (bounds.width - preview_width) / 2.F;
    bounds.width = preview_width;
    constexpr int columns = 8;
    constexpr int rows = 3;
    const float width = bounds.width / static_cast<float>(columns);
    const float height = bounds.height / static_cast<float>(rows);
    for (int y = 0; y < rows; ++y)
    {
        for (int x = 0; x < columns; ++x)
        {
            const auto shade = (x + y) % 2 == 0 ? 0.20F : 0.32F;
            plan.inspector_preview.push_back(
                quad({bounds.x + static_cast<float>(x) * width,
                      bounds.y + static_cast<float>(y) * height, width, height},
                     {shade, shade, shade, 1.F}));
        }
    }

    constexpr float inset = 6.F;
    const ui::layout_rect sample_bounds{bounds.x + inset, bounds.y + inset,
                                        bounds.width - 2.F * inset, bounds.height - 2.F * inset};
    auto sample = quad(sample_bounds, {1, 1, 1, 1});
    if (value.kind == ui::material_kind::texture)
    {
        sample.texture = material_preview_texture_key;
        plan.inspector_pixels = pixels;
    }

    auto resolved = state.resolved();
    if (!resolved)
    {
        return;
    }

    auto& style = *resolved;
    style.shader_source = state.shader.source;
    style.shader = state.shader.key;
    for (auto& vertex : sample.vertices)
    {
        vertex.color = style.tint;
    }

    sample.material = std::move(style);
    plan.inspector_preview.push_back(std::move(sample));
}
} // namespace atlas::editor
