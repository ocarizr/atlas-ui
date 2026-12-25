/** @file @brief Compose model actions and shared Lua behavior behind one UI handler. */
#pragma once
#include "model_sources.hpp"
#include <set>

namespace atlas::ui_content::detail
{
/// @brief Register the exact mounted Lua source once in a candidate domain.
bool register_behavior_source(assets::asset_ref source, scripting::domain& domain,
                              std::set<assets::asset_id>& registered, const construction& options);
/// @brief Initialize a widget-owned registration using only contexts local to that instance.
[[nodiscard]] std::optional<scripting::instance_handle>
make_widget_behavior(const widget_behavior& behavior, scripting::domain& domain,
                     const std::function<std::string(std::string_view)>& context_name,
                     std::span<const authored_animation> animations);
/// @brief Build one per-element registration while retaining declaration order.
[[nodiscard]] std::shared_ptr<ui::input_handler>
make_handler(const element& node, const model_map& models,
             const std::shared_ptr<scripting::domain>& domain,
             std::set<assets::asset_id>& registered, const construction& options,
             std::span<const event_action> events);
/// @brief Compose pre-acquired entry behavior without retaining construction/storage references.
[[nodiscard]] std::shared_ptr<ui::input_handler> make_entry_handler(
    const element& node, const model_map& models, const std::shared_ptr<scripting::domain>& domain,
    std::optional<scripting::instance_handle> script, std::span<const event_action> events,
    std::function<void(const event_action&)> dispatch,
    const diagnostics::services& destinations = {});
} // namespace atlas::ui_content::detail
