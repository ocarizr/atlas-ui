/** @file @brief Owned preview diagnostics and explicitly structural bounded traversal planning. */
#include "preview_state.hpp"
#include <algorithm>

namespace atlas::editor_flow
{
/// @brief Built-in Back and viewport exits do not belong to the previous explicit route.
std::string preview::impl::runtime::request_name() const
{
    return route_in_flight ? "Flow route " + route : "Navigation";
}

/// @brief Capture the failed private screen and condition while their identities are available.
void preview::impl::reject(const std::string& reason)
{
    std::string context;
    if (pending)
    {
        const auto& screens = pending->candidate.graph().screens;
        if (cursor < screens.size())
        {
            context = "Flow screen " + screens[cursor].id + " ";
        }

        if (!pending->binding_route.empty())
        {
            context += "route " + std::string{pending->binding_route} + " ";
        }
    }

    diagnostic = context + reason;
    diagnostics::write(sinks, diagnostics::log_level::warning, "editor.flow.preview", diagnostic);
    probe.reset();
    close(pending);
}

/// @brief Inspector choices always refer to the applied graph, even while its draft changes.
std::vector<std::string> preview::routes() const
{
    if (!impl_->check())
    {
        return {};
    }

    std::vector<std::string> result;
    if (impl_->active)
    {
        for (const auto& edge : impl_->active->candidate.graph().transitions)
        {
            result.push_back(edge.id);
        }
    }

    return result;
}

bool preview::running() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->active != nullptr;
} ///< Active snapshot.

bool preview::applying() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->pending != nullptr;
} ///< Private apply.

std::string_view preview::diagnostic() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->diagnostic;
} ///< Last result.

ui_content::flow_status preview::status() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->status;
} ///< Last sync.

std::string_view preview::active_route() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->active ? std::string_view{impl_->active->route} : std::string_view{};
} ///< Exact route.

/// @brief Copy diagnostics before the next publication invalidates borrowed views.
std::vector<preview_screen> preview::presentation() const
{
    if (!impl_->check())
    {
        return {};
    }

    std::vector<preview_screen> result;
    if (impl_->active)
    {
        for (const auto& item : impl_->active->flow->presentation())
        {
            result.push_back({std::string{item.region}, std::string{item.screen},
                              item.view->authored_id(item.view->input().focused()), item.input,
                              item.popup.has_value()});
        }
    }

    return result;
}

/// @brief Inactive history entries retain names rather than complete UI/Lua state.
std::vector<std::pair<std::string, std::vector<std::string>>> preview::history() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->active ? impl_->active->flow->history()
                         : std::vector<std::pair<std::string, std::vector<std::string>>>{};
}

/// @brief Guard diagnostics reflect real invocations, never guessed structural reachability.
std::vector<std::pair<std::string, bool>> preview::conditions() const
{
    if (!impl_->check())
    {
        return {};
    }

    return impl_->active ? impl_->active->evaluated : std::vector<std::pair<std::string, bool>>{};
}

/// @brief The runtime graph caps traversal; arbitrary Lua conditions still require fixtures/replay.
traversal_plan preview::plan(std::string_view from, std::string_view to) const
{
    if (!impl_->check())
    {
        return {};
    }

    if (!impl_->active)
    {
        return {};
    }

    traversal_plan result;
    auto routes = ui_content::plan_flow_path(impl_->active->candidate.graph(), from, to);
    if (!routes)
    {
        return {};
    }

    result.routes = std::move(*routes);
    for (const auto& route : result.routes)
    {
        if (std::ranges::any_of(impl_->active->candidate.conditions(),
                                [&](const auto& value)
                                {
                                    return value.transition == route;
                                }))
        {
            result.conditioned.push_back(route);
        }
    }

    return result;
}
} // namespace atlas::editor_flow
