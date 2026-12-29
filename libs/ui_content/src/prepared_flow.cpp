/** @file @brief Prepare and verify Flow graph dependencies using the typed catalog. */
#include "flow_links.hpp"
#include "prepared_binary.hpp"
#include "prepared_flow_loader.hpp"
#include "storage.hpp"
#include <atlas/diagnostics/services.hpp>
#include <map>
#include <set>

namespace atlas::ui_content
{
namespace
{
using closure_map = std::map<assets::asset_id, prepared_dependency>; ///< Unique typed identities.
using screen_set = std::set<assets::asset_ref>; ///< Distinct assets referenced by menu nodes.

/// @brief Catalog dependencies describe authored identities independent of paths or encoding.
bool add_dependency(closure_map& closure, const prepared_dependency& entry)
{
    if (!entry.revision || !assets::try_format_id(entry.source.id).has_value())
    {
        return false;
    }

    const auto [found, inserted] = closure.try_emplace(entry.source.id, entry);
    return (inserted || found->second == entry) &&
           closure.size() <= detail::max_prepared_dependencies;
}

/// @brief View dependencies are restricted to the asset families admitted by the view codec.
bool view_dependency(assets::asset_ref screen, assets::asset_ref reference)
{
    switch (reference.type)
    {
        case assets::asset_type::ui:
        case assets::asset_type::menu:
        case assets::asset_type::submenu:
        case assets::asset_type::popup:
        case assets::asset_type::widget:
            return reference == screen;
        case assets::asset_type::view_model:
        case assets::asset_type::script:
        case assets::asset_type::text_style:
        case assets::asset_type::font:
        case assets::asset_type::texture:
        case assets::asset_type::shader:
        case assets::asset_type::material:
            return true;
        default:
            return false;
    }
}

/// @brief Require a unique sorted closure including each view's own revision.
bool add_screen(closure_map& closure, const prepared_flow_screen& screen)
{
    if (screen.dependencies.size() > detail::max_prepared_dependencies)
    {
        return false;
    }

    std::optional<assets::asset_ref> previous;
    bool includes_screen = false;
    for (const auto& entry : screen.dependencies)
    {
        if ((previous && *previous >= entry.source) ||
            !view_dependency(screen.source, entry.source))
        {
            return false;
        }

        if (!add_dependency(closure, entry))
        {
            return false;
        }

        includes_screen |= entry.source == screen.source;
        previous = entry.source;
    }

    return includes_screen;
}

/// @brief Collect unique typed references even when several menu IDs use one UI document.
screen_set screen_assets(const flow_document& graph)
{
    screen_set result;
    for (const auto& screen : graph.screens)
    {
        result.insert(screen.asset);
    }

    return result;
}

/// @brief Reject missing authored element bindings while preparation has the UI document.
bool validate_screen_controls(const flow_document& graph, const prepared_view& view)
{
    std::set<std::string_view> ids;
    std::set<std::string_view> menus;
    for (const auto& element : view.view.elements)
    {
        ids.insert(element.id);
    }

    for (const auto& screen : graph.screens)
    {
        if (screen.asset == view.source)
        {
            menus.insert(screen.id);
            if (!screen.focus.empty() && !ids.contains(screen.focus))
            {
                return false;
            }
        }
    }

    for (const auto& region : graph.regions)
    {
        if (!menus.contains(region.owner) || region.host.empty())
        {
            continue;
        }

        const auto host = std::ranges::find(view.view.elements, region.host, &element::id);
        if (host == view.view.elements.end() ||
            std::holds_alternative<ui::leaf_layout>(host->panel))
        {
            return false;
        }
    }

    for (const auto& edge : graph.transitions)
    {
        if (edge.enabled && menus.contains(edge.from) && !edge.control.empty() &&
            !ids.contains(edge.control))
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Validate exact direct screen mappings and merge their dependency closure.
std::optional<std::vector<prepared_dependency>> flow_dependencies(const prepared_flow& source)
{
    if (source.source.source.type != assets::asset_type::flow || !detail::valid_flow(source.graph))
    {
        return std::nullopt;
    }

    const auto expected = screen_assets(source.graph);
    if (!std::ranges::equal(source.screens, expected, {}, &prepared_flow_screen::source))
    {
        return std::nullopt;
    }

    closure_map closure;
    if (!add_dependency(closure, source.source))
    {
        return std::nullopt;
    }

    for (const auto& screen : source.screens)
    {
        if (!add_screen(closure, screen))
        {
            return std::nullopt;
        }
    }

    std::vector<prepared_dependency> result;
    result.reserve(closure.size());
    for (const auto& entry : closure)
    {
        result.push_back(entry.second);
    }

    return result;
}

/// @brief Resolve every screen once using the same validation as the normal UI cooker.
std::optional<prepared_flow> prepare_flow(assets::asset_ref source, const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.flow.prepare", "ui.content"}};
    auto graph = load_flow(source, options);
    const auto info = options.storage.try_describe(source);
    if (!graph || !info.has_value())
    {
        scope.fail();
        return std::nullopt;
    }

    prepared_flow result{{source, info.value_if()->revision}, std::move(*graph), {}};
    for (const auto& screen : screen_assets(result.graph))
    {
        auto view = prepare_view(screen, options);
        if (!view || !validate_screen_controls(result.graph, *view))
        {
            scope.fail();
            return std::nullopt;
        }

        result.screens.push_back({screen, std::move(view->dependencies)});
    }

    const auto closure = flow_dependencies(result);
    if (!closure || !detail::validate_prepared_mount(*closure, options))
    {
        scope.fail();
        return std::nullopt;
    }

    return result;
}

/// @brief Load the complete graph record and check revisions against the current catalog.
std::optional<prepared_flow> load_prepared_flow(assets::asset_ref source,
                                                const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.flow.load_prepared", "ui.content"}};
    if (source.type != assets::asset_type::flow)
    {
        scope.fail();
        return std::nullopt;
    }

    const auto metadata = options.storage.try_describe(source);
    if (!metadata.has_value())
    {
        scope.fail();
        return std::nullopt;
    }

    const auto bytes = detail::acquire(*metadata.value_if(), detail::max_prepared_bytes, options);
    if (!bytes)
    {
        scope.fail();
        return std::nullopt;
    }

    auto result = try_decode_prepared_flow(std::as_bytes(std::span{*bytes}));
    if (!result || result->source.source != source)
    {
        scope.fail();
        return std::nullopt;
    }

    const auto closure = flow_dependencies(*result);
    if (!closure || !detail::validate_prepared_mount(*closure, options))
    {
        scope.fail();
        return std::nullopt;
    }

    return result;
}

/// @brief Keep staged screen reads and owner publication in the same Flow Manager implementation.
std::unique_ptr<flow_manager> build_prepared_flow(const prepared_flow& source,
                                                  const construction& options)
{
    diagnostics::operation_measurement scope{options.diagnostics,
                                             {"ui.flow.build_prepared", "ui.content"}};
    const auto closure = flow_dependencies(source);
    if (!closure || !detail::validate_prepared_mount(*closure, options))
    {
        scope.fail();
        return {};
    }

    if (!options.materials.empty() || !options.model_schemas.empty())
    {
        scope.fail();
        return {};
    }

    return std::make_unique<flow_manager>(
        source.graph, detail::make_prepared_flow_loader(options, source.screens),
        options.diagnostics);
}
} // namespace atlas::ui_content
