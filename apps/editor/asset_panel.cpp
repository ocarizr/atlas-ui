/** @file @brief Bounded asset browsing, path search and reference inspection. */
#include "asset_panel.hpp"
#include <algorithm>
#include <utility>

namespace atlas::editor
{
/// @brief Expose only snapshot metadata to the Designer's independent element library.
std::span<const assets::asset_record> asset_panel::catalog_records() const
{
    return repository_.snapshot().document().records;
}

/// @brief Origin configuration remains independent of project scaffolding.
asset_panel::asset_panel(asset_repository& repository, std::filesystem::path root,
                         code_launcher launch_code)
    : repository_{repository}, root_{std::move(root)}, launch_code_{std::move(launch_code)},
      materials_{repository}
{
}

/// @brief Refuse stale row actions after deletion or type changes.
std::optional<assets::asset_ref> asset_panel::selected() const
{
    if (!selected_ || !repository_.snapshot().try_resolve(*selected_).has_value())
    {
        return {};
    }

    return *selected_;
}

/// @brief Search consumes only collected key events.
bool asset_panel::keyboard(std::span<const input::event> events)
{
    bool changed = false;
    for (const auto& event : events)
    {
        if (event.kind != input::event_kind::control_changed ||
            event.device.kind != input::device_kind::keyboard || event.value.x <= 0)
        {
            continue;
        }

        if (event.control == static_cast<unsigned>(input::key::escape))
        {
            query_.clear();
            changed = true;
        }
        else if (event.control == static_cast<unsigned>(input::key::left) && !query_.empty())
        {
            query_.pop_back();
            changed = true;
        }
        else if (((event.control >= 'A' && event.control <= 'Z') ||
                  (event.control >= '0' && event.control <= '9')) &&
                 query_.size() < 64)
        {
            query_.push_back(static_cast<char>(event.control));
            changed = true;
        }
    }

    if (changed)
    {
        page_ = 0;
    }

    return changed;
}

/// @brief Search only when the dock text control has keyboard focus.
bool asset_panel::search_input(std::span<const input::event> events, std::string_view field)
{
    if (field.starts_with("material-"))
    {
        return materials_.input(events, field);
    }

    bool changed = false;
    auto& entry = shader_name_ ? *shader_name_ : dock_query_;
    for (const auto& event : events)
    {
        if (event.kind == input::event_kind::text_input)
        {
            changed |= entry.append(event.control);
        }
        else if (event.kind == input::event_kind::control_changed &&
                 event.device.kind == input::device_kind::keyboard && event.value.x > 0)
        {
            if (event.control == static_cast<unsigned>(input::key::backspace))
            {
                entry.backspace();
                changed = true;
            }
            else if (event.control == static_cast<unsigned>(input::key::escape))
            {
                if (shader_name_)
                {
                    shader_name_.reset();
                    status_.clear();
                    return true;
                }

                entry.clear();
                changed = true;
            }
        }
    }

    if (changed && !shader_name_)
    {
        change_content_query();
    }

    return changed;
}

/// @brief Compose the selected shared material alongside the active document.
bool asset_panel::append_material_inspector(panel_plan& plan, ui::layout_rect bounds) const
{
    if (materials_.creating())
    {
        materials_.append_creation(plan, bounds);
        return true;
    }

    if (!materials_.visible())
    {
        return false;
    }

    materials_.append(plan, bounds);
    return true;
}

/// @brief Leave asset editing without discarding the staged values.
void asset_panel::close_material_inspector()
{
    materials_.close();
}

/// @brief Keep the same typed asset rows and drag offers in either browser arrangement.
void asset_panel::append_rows(panel_plan& plan, ui::layout_rect bounds, std::size_t per_page,
                              std::string_view query)
{
    const auto rows = repository_.browse(type_, query);
    const auto pages = std::max(std::size_t{1}, (rows.size() + per_page - 1) / per_page);
    page_ %= pages;
    for (std::size_t i = page_ * per_page; i < std::min(rows.size(), (page_ + 1) * per_page); ++i)
    {
        const auto& row = rows[i];
        append_asset_row(
            plan, {bounds.x, bounds.y + static_cast<float>(i % per_page) * 25, bounds.width, 23},
            row.record, row.missing, row.record.source.path);
    }
}

/// @brief Render one catalog row with its stable selection and eligible drag offer.
void asset_panel::append_asset_row(panel_plan& plan, ui::layout_rect bounds,
                                   const assets::asset_record& record, bool missing,
                                   const std::string& label)
{
    const auto is_selected = selected_ == record.reference;
    plan.controls.push_back({.bounds = bounds,
                             .color = {0.14F, 0.21F, 0.30F, 1},
                             .label = (missing ? "Missing " : "") + label,
                             .action = {record.reference.type == assets::asset_type::shader &&
                                                !missing && has_code_project()
                                            ? control_kind::assets_shader_select
                                            : control_kind::assets_select,
                                        assets::format_id(record.reference.id)},
                             .color_key = is_selected ? "accent" : "",
                             .selected = is_selected});
    if (!missing && (record.reference.type == assets::asset_type::texture ||
                     record.reference.type == assets::asset_type::material))
    {
        plan.controls.back().source = ui::drag_source_options{
            ui::drag_payload::text("atlas.asset", assets::format_id(record.reference.id)),
            ui::drag_operations::copy};
    }
}

/// @brief Materialize bounded Atlas rows and command buttons.
void asset_panel::append(panel_plan& plan)
{
    const auto bounds = plan.preview;
    plan.tool = ui::paint_snapshot{};
    const auto button = [&](float x, float y, float width, std::string title, control_kind kind,
                            std::string target = {})
    {
        plan.controls.push_back({{bounds.x + x, bounds.y + y, width, 23},
                                 {0.14F, 0.21F, 0.30F, 1},
                                 std::move(title),
                                 {kind, std::move(target)}});
    };
    const auto label = [&](float y, std::string text)
    {
        plan.controls.push_back({{bounds.x + 4, bounds.y + y, std::max(1.F, bounds.width - 8), 22},
                                 {0, 0, 0, 0},
                                 std::move(text)});
    };
    button(4, 0, 110, std::string{assets::format_type(type_)}, control_kind::assets_type);
    button(118, 0, 62, "Import", control_kind::assets_import);
    button(184, 0, 62, "Undo", control_kind::assets_undo);
    button(250, 0, 62, "Redo", control_kind::assets_redo);
    button(316, 0, 62, "Cancel", control_kind::assets_cancel);
    label(26, "Search: " + query_ + " (type; Left erases; Esc clears)");
    append_rows(plan, {bounds.x + 4, bounds.y + 54, std::max(1.F, bounds.width - 8), 175}, 7,
                query_);

    button(4, 232, 62, "Next", control_kind::assets_next);
    button(70, 232, 62, "Move", control_kind::assets_move);
    button(136, 232, 62, "Relink", control_kind::assets_relink);
    button(202, 232, 62, "Refresh", control_kind::assets_refresh);
    button(268, 232, 62, "Remove", control_kind::assets_remove);
    button(334, 232, 62, "Assign", control_kind::assets_assign);
    button(4, 258, 62, "Open UI", control_kind::assets_open);
    button(70, 258, 90, "Settings +", control_kind::assets_settings);
    const auto progress = repository_.progress();
    label(284, repository_.busy() ? "Loading source " + std::to_string(progress.completed) + " / " +
                                        std::to_string(progress.total) + " bytes"
                                  : status_);
    if (selected_)
    {
        const auto& records = repository_.snapshot().document().records;
        const auto found = std::ranges::find(records, *selected_, &assets::asset_record::reference);
        if (found != records.end())
        {
            label(308, assets::format_id(found->reference.id));
            label(332, "Revision " + std::to_string(found->revision) + " | " + found->importer +
                           " | settings " + std::to_string(found->settings_version));
            label(356, "Dependencies " + std::to_string(found->dependencies.size()) +
                           " | References " +
                           std::to_string(repository_.dependents(*selected_).size()));
        }
    }
}

/// @brief Surface failures without replacing committed metadata.
bool asset_panel::poll(document_workspace* documents, jobs::job_system& jobs,
                       const diagnostics::services& sinks)
{
    const bool image_changed = materials_.poll_preview(jobs, sinks);
    if (!repository_.busy())
    {
        return image_changed;
    }

    inspection_issue issue{};
    if (repository_.poll(&issue))
    {
        if (const auto refreshed = std::exchange(refreshing_shader_, std::nullopt))
        {
            status_ = "Shader source refreshed";
            materials_.catalog_changed(*refreshed, jobs, sinks);
        }
        else
        {
            status_ = active_import_.empty() ? "Catalog saved" : "Imported " + active_import_;
        }

        files_.reset();
        active_import_.clear();
        if (documents)
        {
            if (!documents->refresh_assets(mount_editor_assets(repository_, root_, jobs, sinks)))
            {
                status_ = "Preview refresh failed";
            }
        }

        return true;
    }

    if (issue == inspection_issue::invalid_shader)
    {
        status_ = "Shader refresh failed. Preview revision unchanged. Shader bindings are "
                  "incompatible";
        if (const auto rejected = std::exchange(refreshing_shader_, std::nullopt))
        {
            materials_.stale(*rejected, "Shader bindings are incompatible");
        }

        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.assets", status_);
    }

    if (issue == inspection_issue::source_changed || issue == inspection_issue::invalid_content)
    {
        status_ = "Asset source changed or invalid";
        if (const auto rejected = std::exchange(refreshing_shader_, std::nullopt))
        {
            materials_.stale(*rejected, status_);
        }

        diagnostics::write(sinks, diagnostics::log_level::warning, "editor.assets", status_);
    }

    if (issue == inspection_issue::budget_exhausted || issue == inspection_issue::write_failed)
    {
        refreshing_shader_.reset();
        status_ = issue == inspection_issue::budget_exhausted ? "Import buffer budget exhausted"
                                                              : "Import write failed";
    }

    if (issue == inspection_issue::acquisition_failed)
    {
        status_ = "Asset source acquisition failed";
        if (const auto rejected = std::exchange(refreshing_shader_, std::nullopt))
        {
            materials_.stale(*rejected, status_);
        }
    }

    if (issue == inspection_issue::presentation_mismatch)
    {
        status_ = "UI presentation kind differs from its catalog type";
    }

    if (issue == inspection_issue::invalid_view_model)
    {
        status_ = "Invalid ViewModel definition";
    }

    if (issue == inspection_issue::invalid_localization)
    {
        status_ = "Invalid localization collection";
    }

    if (!repository_.busy())
    {
        active_import_.clear();
    }

    if (!repository_.busy() && std::exchange(refreshing_shader_, std::nullopt))
    {
        status_ = "Shader source unchanged";
    }

    const auto completed = repository_.busy() ? repository_.progress().completed : 0;
    const auto previous = std::exchange(displayed_bytes_, completed);
    return image_changed || !repository_.busy() || previous != completed;
}
} // namespace atlas::editor
