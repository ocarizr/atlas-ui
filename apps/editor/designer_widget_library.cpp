/** @file @brief Project widget choices backed by typed catalog records. */
#include "designer_authoring.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
constexpr std::array<float, 4> button_color{0.14F, 0.21F, 0.30F, 1}; ///< Fallback chrome control.

/// @brief Use the file name as the initial display label while retaining the full asset identity.
std::string widget_name(std::string_view path)
{
    const auto separator = path.find_last_of('/');
    return std::string{separator == std::string_view::npos ? path : path.substr(separator + 1)};
}
} // namespace

/// @brief Keep section and pagination commands local to the element library.
bool designer_authoring::execute_library_command(std::string_view target, document_session& session,
                                                 std::string& status)
{
    if (target.starts_with("widget:"))
    {
        const auto id = assets::try_parse_id(target.substr(7));
        if (!id.has_value())
        {
            status = "Invalid widget identity";
            return true;
        }

        (void)place_widget({*id.value_if(), assets::asset_type::widget}, session.selected(),
                           session, status);
    }
    else if (target == "library-widgets" || target == "library-builtins")
    {
        project_widgets_ = target == "library-widgets";
        wrap_ = false;
    }
    else if (target == "widget-next")
    {
        ++widget_page_;
    }
    else if (target == "builtin-next")
    {
        ++builtin_page_;
    }
    else
    {
        return false;
    }

    return true;
}

/// @brief Show project assets and retain the IDs offered by the current page.
void designer_authoring::append_widget_library(panel_plan& plan, ui::layout_rect bounds,
                                               const document_session& session,
                                               std::span<const assets::asset_record> records)
{
    widget_names_.clear();
    std::vector<const assets::asset_record*> widgets;
    for (const auto& record : records)
    {
        if (record.reference.type == assets::asset_type::widget)
        {
            widgets.push_back(&record);
        }
    }

    if (bounds.height < 24)
    {
        return;
    }

    if (widgets.empty())
    {
        plan.controls.emplace_back(ui::layout_rect{bounds.x + 8, bounds.y, bounds.width - 16, 23},
                                   std::array<float, 4>{}, "No project widget assets");
        return;
    }

    const auto visible = static_cast<std::size_t>(std::max(1.F, bounds.height / 27.F));
    const auto per_page =
        widgets.size() > visible ? std::max(std::size_t{1}, visible - 1) : visible;
    widget_page_ %= (widgets.size() - 1) / per_page + 1;
    const auto first = widget_page_ * per_page;
    auto y = bounds.y;
    for (auto i = first; i < std::min(first + per_page, widgets.size()); ++i)
    {
        const auto& record = *widgets[i];
        const auto id = assets::format_id(record.reference.id);
        const auto label = widget_name(record.source.path);
        widget_names_.emplace(record.reference, label);
        auto& item = plan.controls.emplace_back(
            ui::layout_rect{bounds.x + 8, y, bounds.width - 16, 24}, button_color,
            "Add widget " + label, control_action{control_kind::designer, "widget:" + id});
        item.help = session.widget_rejection(record.reference, session.selected());
        item.source = ui::drag_source_options{ui::drag_payload::text(widget_payload, id),
                                              ui::drag_operations::copy};
        y += 27;
    }

    if (widgets.size() > per_page && visible > 1)
    {
        plan.controls.emplace_back(ui::layout_rect{bounds.x + 8, y, bounds.width - 16, 24},
                                   button_color, "More project widgets",
                                   control_action{control_kind::designer, "widget-next"});
    }
}

/// @brief Apply a current project source choice without copying its authored subtree.
bool designer_authoring::place_widget(assets::asset_ref reference, std::string_view parent,
                                      document_session& session, std::string& status)
{
    status = session.widget_rejection(reference, parent);
    if (!status.empty())
    {
        return false;
    }

    const auto name = widget_names_.find(reference);
    if (!session.insert_widget(parent, reference,
                               name == widget_names_.end() ? std::string_view{} : name->second))
    {
        status = "The widget source could not be placed";
        return false;
    }

    return true;
}
} // namespace atlas::editor
