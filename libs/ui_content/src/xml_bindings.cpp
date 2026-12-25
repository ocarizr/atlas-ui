/** @file @brief Typed model property, action and script declarations in UI XML. */
#include "xml_fields.hpp"

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Decode an exact scalar variant without converting strings or numeric types implicitly.
void argument(fields& xml, mvvm::value& data)
{
    auto type = mvvm::type_of(data);
    xml.choice("type", type, std::array{"boolean", "integer", "number", "text"});
    if (xml.reading())
    {
        switch (type)
        {
            case mvvm::value_type::boolean:
                data = false;
                break;
            case mvvm::value_type::integer:
                data = std::int64_t{};
                break;
            case mvvm::value_type::number:
                data = 0.;
                break;
            case mvvm::value_type::text:
                data = std::string{};
                break;
        }
    }

    std::visit(
        [&](auto& scalar)
        {
            xml.value("value", scalar, true);
        },
        data);
}

/// @brief Encode model names and scalar property vocabulary, including explicit reverse writes.
void property_fields(fields& xml, property_binding& data)
{
    xml.value("model", data.model, true);
    xml.value("field", data.binding.source, true);
    if (xml.reading() && !xml.node().attribute("property"))
    {
        xml.reject();
        return;
    }

    auto target = data.binding.target == ui::property::text
                      ? std::uint8_t{4}
                      : static_cast<std::uint8_t>(data.binding.target);
    xml.choice("property", target, std::array{"width", "height", "opacity", "visible", "text"});
    if (xml.reading())
    {
        data.binding.target = target == 4 ? ui::property::text : static_cast<ui::property>(target);
    }

    xml.choice("mode", data.binding.mode, std::array{"one-way", "two-way"});
}

/// @brief Serialize semantic input actions and their route/phase filters by authored name.
void action_fields(fields& xml, action_binding& data)
{
    xml.value("model", data.model, true);
    auto& route = data.binding;
    xml.value("name", route.action, true);
    xml.choice("event", route.event,
               std::array{"start",          "enable",         "disable",        "end",
                          "process-input",  "tick",           "late-tick",      "end-frame",
                          "pointer-move",   "pointer-down",   "pointer-up",     "pointer-cancel",
                          "pointer-enter",  "pointer-leave",  "capture-lost",   "key-down",
                          "key-up",         "focus-gained",   "focus-lost",     "action",
                          "ensure-visible", "pointer-scroll", "activate",       "drag-prepare",
                          "drag-started",   "drag-query",     "drag-enter",     "drag-over",
                          "drag-leave",     "drag-drop",      "drag-completed", "drag-cancelled"});
    xml.choice("route", route.route, std::array{"direct", "capture", "target", "bubble"});
    if (route.event == ui::event_kind::action)
    {
        xml.value("input-action", route.input_action, true);
        xml.choice("input-phase", route.input_phase,
                   std::array{"started", "ongoing", "performed", "completed", "cancelled"});
    }
}

/// @brief Preserve stable Flow permissions and registry identities in the owning UI asset.
void event_fields(fields& xml, event_action& data)
{
    xml.choice("event", data.event, std::array{"click", "focus-enter", "focus-exit"});
    xml.value("action", data.action, true);
    xml.value("context", data.context);
    xml.value("screen", data.screen);
    xml.value("route", data.route);
    xml.value("input-action", data.input_action);
    xml.value("region", data.region);
}

/// @brief Script source and model context form one isolated shared-domain registration.
void behavior_fields(fields& xml, behavior& data)
{
    xml.reference("asset", data.source, assets::asset_type::script);
    xml.value("model", data.model, true);
}

/// @brief Admit a bounded ordered list of exact action arguments.
bool read_arguments(pugi::xml_node node, std::vector<mvvm::value>& target)
{
    for (auto child : node.children())
    {
        if (child.type() == pugi::node_comment)
        {
            continue;
        }

        if (child.type() != pugi::node_element || std::string_view{child.name()} != "arg" ||
            target.size() == 32)
        {
            return false;
        }

        fields xml{child, true};
        if (!child.attribute("type"))
        {
            return false;
        }

        argument(xml, target.emplace_back());
        if (!xml.finish())
        {
            return false;
        }

        if (!expect_empty(child))
        {
            return false;
        }
    }

    return true;
}
} // namespace

/// @brief Reject unknown sections and enforce per-element descriptor limits before appending.
bool read_binding(pugi::xml_node node, element& target)
{
    fields xml{node, true};
    const std::string_view name = node.name();
    if (name == "bind" && target.properties.size() < 4)
    {
        property_fields(xml, target.properties.emplace_back());
    }
    else if (name == "action" && target.actions.size() < 64)
    {
        auto& action = target.actions.emplace_back();
        action_fields(xml, action);
        if (!read_arguments(node, action.binding.arguments))
        {
            return false;
        }

        return xml.finish();
    }
    else if (name == "behavior" && !target.script)
    {
        behavior_fields(xml, target.script.emplace());
    }
    else if (name == "event-action" && target.events.size() < 64)
    {
        auto& event = target.events.emplace_back();
        event_fields(xml, event);
        if (!read_arguments(node, event.arguments))
        {
            return false;
        }

        return xml.finish();
    }
    else
    {
        return false;
    }

    if (!xml.finish())
    {
        return false;
    }

    if (!expect_empty(node))
    {
        return false;
    }

    return true;
}

/// @brief Emit declarations without runtime schema slots or Lua registry references.
bool write_bindings(pugi::xml_node node, const element& source)
{
    for (auto event : source.events)
    {
        auto target = node.append_child("event-action");
        fields xml{target, false};
        event_fields(xml, event);
        if (!xml.finish())
        {
            return false;
        }

        for (auto& value : event.arguments)
        {
            fields xml_arg{target.append_child("arg"), false};
            argument(xml_arg, value);
            if (!xml_arg.finish())
            {
                return false;
            }
        }
    }

    for (auto property : source.properties)
    {
        fields xml{node.append_child("bind"), false};
        property_fields(xml, property);
        if (!xml.finish())
        {
            return false;
        }
    }

    for (auto action : source.actions)
    {
        auto target = node.append_child("action");
        fields xml{target, false};
        action_fields(xml, action);
        if (!xml.finish())
        {
            return false;
        }

        for (auto& value : action.binding.arguments)
        {
            fields xml_arg{target.append_child("arg"), false};
            argument(xml_arg, value);
            if (!xml_arg.finish())
            {
                return false;
            }
        }
    }

    if (source.script)
    {
        auto script = *source.script;
        fields xml{node.append_child("behavior"), false};
        behavior_fields(xml, script);
        if (!xml.finish())
        {
            return false;
        }
    }

    return true;
}
} // namespace atlas::ui_content::detail
