/** @file @brief Explicit Atlas Flow preview controls, isolated runtime and owned diagnostics. */
#include "flow_panel.hpp"
#include "palette_authoring.hpp"
#include <algorithm>
#include <set>

namespace atlas::editor
{
/// @brief Existing running instances retain their contract until explicitly stopped.
bool flow_panel::require_preview_palette(const ui::palette& candidate) const
{
    if (preview_palette_ &&
        (!preview_palette_->snapshot() || !preview_palette_->snapshot()->compatible(candidate)) &&
        preview_ && (preview_->running() || preview_->applying()))
    {
        return false;
    }

    return true;
}

/// @brief Compatible selections reuse the context held by every loaded screen.
bool flow_panel::bind_preview_palette(std::shared_ptr<ui::palette_context> colors)
{
    if (!colors || !colors->snapshot() || !require_preview_palette(*colors->snapshot()))
    {
        return false;
    }

    preview_palette_ = std::move(colors);
    return true;
}

/// @brief Typed acquisition uses the application mount and shared allocator, never direct files.
bool flow_panel::bind_preview(const jobs::job_dispatcher& jobs,
                              std::shared_ptr<streaming::catalog_streamer> storage,
                              std::shared_ptr<std::pmr::memory_resource> memory)
{
    if (!storage || !storage->valid())
    {
        return false;
    }

    preview_ = std::make_unique<editor_flow::preview>(jobs, memory, sinks_);
    preview_memory_ = std::move(memory);
    preview_storage_ = std::move(storage);
    return true;
}

/// @brief Freeze discovered modules on explicit apply; live authoring never mutates running Lua.
bool flow_panel::preview_command(std::string_view action)
{
    if (!action.starts_with("preview:"))
    {
        return false;
    }

    if (!preview_)
    {
        reject("Attach preview storage before applying a Flow");
        return true;
    }

    const auto operation = action.substr(8);
    if (operation == "apply" || operation == "play")
    {
        apply_preview();
    }
    else if (operation == "apply-selected")
    {
        const auto selected = tool_.selection();
        if (selected.size() != 1 || selected.front().kind != editor_flow::item_kind::screen)
        {
            reject("Select one screen to start the Flow preview");
            return true;
        }

        apply_preview(selected.front().id);
    }
    else if (operation == "graph")
    {
        preview_visible_ = false;
    }
    else if (operation == "restart")
    {
        if (!preview_->restart())
        {
            reject("Flow restart rejected");
            return true;
        }

        preview_visible_ = true;
    }
    else if (operation == "show")
    {
        preview_visible_ = true;
    }
    else if (operation == "stop" || operation == "stop-ribbon")
    {
        preview_->stop();
        preview_quads_.clear();
    }
    else if (operation == "cancel")
    {
        preview_->cancel();
    }
    else if (operation == "next-route")
    {
        ++preview_route_;
    }
    else if (operation == "route")
    {
        const auto routes = preview_->routes();
        if (!routes.empty())
        {
            (void)preview_->request(routes[preview_route_ % routes.size()]);
        }
    }
    else
    {
        return false;
    }

    return true;
}

/// @brief Snapshot current graph/catalog/registrations once, outside per-frame dispatch.
void flow_panel::apply_preview(std::string entry)
{
    const auto mount = preview_mount_ ? preview_mount_() : preview_storage_;
    if (!mount)
    {
        reject("Preview mount factory returned no storage");
        return;
    }

    const auto candidate = document_.edit().compile(
        [mount](auto reference)
        {
            return mount->try_describe(reference).has_value();
        });
    if (!candidate)
    {
        reject("Invalid Flow draft");
        return;
    }

    if (!preview_palette_)
    {
        preview_palette_ = std::make_shared<ui::palette_context>(default_project_palette());
    }

    const auto factory = ui_content::make_flow_loader({.storage = *mount,
                                                       .memory = preview_memory_,
                                                       .diagnostics = sinks_,
                                                       .palette = preview_palette_});
    ui_content::flow_loader loader = [mount, factory](auto request)
    {
        return factory(std::move(request));
    };
    const auto sources =
        std::make_shared<const std::vector<scripting::source_asset>>(preview_sources_);
    const auto modules =
        std::make_shared<const std::vector<scripting::callable_module>>(preview_modules_);
    if (!preview_->apply(
            *candidate, std::move(loader),
            [sources, modules](auto& scripts)
            {
                for (const auto& source : *sources)
                {
                    if (!scripts.try_register_source(source).has_value())
                    {
                        return false;
                    }
                }

                for (const auto& module : *modules)
                {
                    if (!scripts.load_callable_module(module))
                    {
                        return false;
                    }
                }

                return true;
            },
            std::move(entry)))
    {
        reject("Flow preview rejected");
        return;
    }

    preview_visible_ = true;
}

/// @brief Advance loading and UI frames without requiring mouse motion to refresh presentation.
bool flow_panel::pump_preview(std::span<const input::event> events, float density,
                              ui::accessibility_frame* accessibility,
                              const ui::accessible_text& resolve)
{
    if (!visible || !preview_visible_ || !preview_active() || preview_bounds_.width <= 0)
    {
        preview_tick_ = {};
        return false;
    }

    application::ui_input_batch input{nullptr};
    if (input.collect(events, density) != input::input_status::ok)
    {
        status_ = "Preview input batch capacity exceeded";
        diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow.preview", status_);
        preview_->cancel();
        return true;
    }

    const auto now = std::chrono::steady_clock::now();
    const auto seconds = preview_tick_ == std::chrono::steady_clock::time_point{}
                             ? 0.F
                             : std::chrono::duration<float>(now - preview_tick_).count();
    preview_tick_ = now;
    auto frame = preview_->frame(
        preview_bounds_, input.values(),
        {.delta_seconds = seconds, .accessibility = accessibility, .accessible_text = resolve});
    if (!frame)
    {
        reject("Flow preview failed");
        preview_->cancel();
        return true;
    }

    preview_quads_ = std::move(*frame);

    return true;
}

/// @brief Summarize the current presentation, history and most recent guard outcomes.
std::vector<std::string> flow_panel::preview_observations() const
{
    std::vector<std::string> rows;
    rows.push_back(preview_->applying()  ? "Validating draft"
                   : preview_->running() ? "Running snapshot"
                                         : "Preview stopped");
    const auto routes = preview_->routes();
    if (!routes.empty())
    {
        rows.push_back("Test route: " + routes[preview_route_ % routes.size()]);
    }

    if (!preview_->active_route().empty())
    {
        rows.push_back("Last route: " + std::string{preview_->active_route()});
    }

    for (const auto& item : preview_->presentation())
    {
        rows.push_back(item.region + ": " + item.screen + (item.popup ? " [popup]" : ""));
        if (!item.focus.empty() || !item.input)
        {
            rows.push_back(item.input ? "Focus: " + item.focus : "Input suspended");
        }
    }

    for (const auto& [region, entries] : preview_->history())
    {
        std::string text = region + " history:";
        for (const auto& entry : entries)
        {
            text += " " + entry;
        }

        rows.push_back(std::move(text));
    }

    const auto conditions = preview_->conditions();
    std::set<std::string_view> shown;
    for (auto it = conditions.rbegin(); it != conditions.rend(); ++it)
    {
        const auto& [edge, allowed] = *it;
        if (shown.insert(edge).second)
        {
            rows.push_back(edge + (allowed ? " allowed" : " blocked"));
        }
    }

    return rows;
}

/// @brief Bounded diagnostics use the same Atlas controls as every other editor panel.
void flow_panel::append_preview(panel_plan& plan)
{
    const auto bounds = plan.preview;
    preview_bounds_ = {bounds.x + 4, bounds.y + 54, std::max(1.F, bounds.width - 256),
                       std::max(1.F, bounds.height - 80)};
    plan.flow_preview = preview_quads_;
    const std::array actions{"graph", "apply", "restart", "cancel", "stop", "next-route", "route"};
    const std::array titles{"Graph", "Apply entry", "Restart",       "Cancel load",
                            "Stop",  "Next route",  "Traverse route"};
    const auto width = std::max(1.F, (bounds.width - 8) / 7 - 4);
    for (std::size_t i = 0; i < actions.size(); ++i)
    {
        plan.controls.push_back(
            {{bounds.x + 4 + static_cast<float>(i) * (width + 4), bounds.y, width, 23},
             {0.14F, 0.21F, 0.30F, 1},
             titles[i],
             {control_kind::flow, "preview:" + std::string{actions[i]}}});
        if (i == 2 || i >= 5)
        {
            plan.controls.back().enabled = preview_->running();
        }

        if (i == 3)
        {
            plan.controls.back().enabled = preview_->applying();
        }

        if (i == 4)
        {
            plan.controls.back().enabled = preview_->running() || preview_->applying();
        }
    }

    const auto rows = preview_observations();
    const auto count = static_cast<std::size_t>(std::max(1.F, bounds.height - 110) / 23);
    for (std::size_t i = 0; i < std::min(count, rows.size()); ++i)
    {
        plan.controls.push_back(
            {{bounds.x + bounds.width - 244, bounds.y + 54 + static_cast<float>(i) * 23, 240, 22},
             {0, 0, 0, 0},
             rows[i]});
    }

    plan.controls.push_back(
        {{bounds.x + 4, bounds.y + bounds.height - 26, std::max(1.F, bounds.width - 8), 23},
         {0, 0, 0, 0},
         status_.empty() ? std::string{preview_->diagnostic()} : status_});
}
} // namespace atlas::editor
