/** @file @brief Strict widget-local clip and keyframe authoring. */
#include "animation_document.hpp"
#include "animation_values.hpp"
#include "xml_fields.hpp"
#include <atlas/ui/material.hpp>
#include <set>

namespace atlas::ui_content::detail
{
namespace
{
/// @brief Stable XML spellings of runtime curve rules.
constexpr std::array curves{"step", "linear", "smoothstep", "cubic", "spring"};
/// @brief Stable XML spellings of authored event destinations.
constexpr std::array targets{"cue", "script", "audio"};

/// @brief Walk a bounded, repeatable list of declarations in source order.
template <class T, class Codec>
void sequence(pugi::xml_node parent, const char* label, std::vector<T>& items, bool reading,
              std::size_t limit, Codec codec)
{
    if (!reading)
    {
        for (auto& value : items)
        {
            codec(parent.append_child(label), value);
        }

        return;
    }

    for (auto child : parent.children(label))
    {
        if (items.size() == limit)
        {
            throw std::invalid_argument("Animation declaration limit exceeded");
        }

        codec(child, items.emplace_back());
    }
}

/// @brief Reject unexpected nested declarations while preserving comments.
void children(pugi::xml_node node, std::initializer_list<std::string_view> allowed)
{
    for (auto child : node.children())
    {
        if (child.type() != pugi::node_comment &&
            (child.type() != pugi::node_element ||
             std::ranges::find(allowed, std::string_view{child.name()}) == allowed.end()))
        {
            throw std::invalid_argument("Unexpected animation child");
        }
    }
}

/// @brief Persist the integer clock without converting through floating point.
void time(fields& xml, const char* label, animation_time& value)
{
    auto count = value.count();
    xml.value(label, count, true);
    value = animation_time{count};
}

/// @brief Use the shared command vocabulary to persist one scalar curve.
void track_xml(pugi::xml_node node, animation_track& track, bool reading)
{
    fields xml{node, reading};
    xml.value("element", track.element, true);
    std::string name{reading ? std::string_view{} : ui::property_name(track.property)};
    xml.value("property", name, true);
    if (reading)
    {
        track.property = static_cast<ui::property>(255);
        for (unsigned index = 0; index <= static_cast<unsigned>(ui::property::paint_alpha); ++index)
        {
            const auto field = static_cast<ui::property>(index);
            if (ui::property_name(field) == name)
            {
                track.property = field;
                break;
            }
        }
    }

    xml.finish();
    children(node, {"key"});
    sequence(
        node, "key", track.keys, reading, max_animation_keys,
        [reading](pugi::xml_node child, animation_key& key)
        {
            fields key_xml{child, reading};
            time(key_xml, "time-ns", key.time);
            key_xml.value("value", key.value, true);
            key_xml.choice("curve", key.curve, curves);
            key_xml.optional("control-1", key.controls[0], key.curve == animation_curve::cubic);
            key_xml.optional("control-2", key.controls[1], key.curve == animation_curve::cubic);
            key_xml.finish();
            expect_empty(child);
        });
}
} // namespace

/// @brief Round trip one document-local clip and its ordered keys.
void animation_xml(pugi::xml_node node, authored_animation& animation, bool reading)
{
    fields xml{node, reading};
    xml.value("id", animation.id, true);
    xml.optional("name", animation.name, !animation.name.empty());
    xml.optional("trigger-model", animation.trigger_model, !animation.trigger_model.empty());
    xml.optional("trigger-action", animation.trigger_action, !animation.trigger_action.empty());
    time(xml, "duration-ns", animation.clip.duration);
    xml.finish();
    children(node, {"track", "event"});
    sequence(node, "track", animation.clip.tracks, reading, max_animation_tracks,
             [reading](auto child, auto& value)
             {
                 track_xml(child, value, reading);
             });
    std::uint32_t order = 0;
    sequence(node, "event", animation.clip.markers, reading, max_animation_markers,
             [reading, &order](pugi::xml_node child, animation_marker& marker)
             {
                 fields event{child, reading};
                 time(event, "time-ns", marker.time);
                 event.value("name", marker.name, true);
                 event.choice("target", marker.target, targets);
                 marker.id = ++order;
                 event.finish();
                 expect_empty(child);
             });
}

/// @brief Reject invalid timing, curve controls and numeric domains before playback.
void validate_animation_track(const animation_track& track, animation_time duration)
{
    if (track.property > ui::property::material_union && !ui::paint_color_slot(track.property))
    {
        throw std::invalid_argument("Animation requires a supported numeric UI property");
    }

    if (track.keys.empty() || track.keys.size() > max_animation_keys)
    {
        throw std::invalid_argument("Animation track must have 1 to 1024 keys");
    }

    animation_time previous{-1};
    for (const auto& key : track.keys)
    {
        if (key.time <= previous || key.time > duration ||
            !ui::valid_scalar(track.property, key.value) || !valid_curve(key.curve, key.controls) ||
            !std::ranges::all_of(key.controls,
                                 [](float value)
                                 {
                                     return std::isfinite(value);
                                 }))
        {
            throw std::invalid_argument("Animation key time, value or curve is invalid");
        }

        previous = key.time;
    }
}

/// @brief Check widget ownership and persistence invariants before construction.
void validate_animations(const document& source)
{
    if (source.animations.size() > max_animation_clips)
    {
        throw std::invalid_argument("Too many widget animations");
    }

    std::set<std::string_view> names;
    for (const auto& animation : source.animations)
    {
        const auto& clip = animation.clip;
        mvvm::validate_text(animation.id, 64);
        mvvm::validate_text(animation.name, 64);
        mvvm::validate_text(animation.trigger_model, 64);
        mvvm::validate_text(animation.trigger_action, 64);
        if (animation.id.empty() || !names.insert(animation.id).second ||
            clip.duration <= animation_time{} || clip.tracks.size() > max_animation_tracks ||
            clip.markers.size() > max_animation_markers ||
            animation.trigger_model.empty() != animation.trigger_action.empty() ||
            (!animation.trigger_model.empty() &&
             ((clip.tracks.empty() && clip.markers.empty()) ||
              std::ranges::find(source.models, animation.trigger_model, &model_context::name) ==
                  source.models.end())))
        {
            throw std::invalid_argument("Invalid widget animation identity, duration or trigger");
        }

        std::set<std::pair<std::string_view, ui::property>> channels;
        for (const auto& track : clip.tracks)
        {
            validate_animation_track(track, clip.duration);
            const auto target = std::ranges::find(source.elements, track.element, &element::id);
            if (target == source.elements.end() || target->widget ||
                !channels.emplace(track.element, track.property).second)
            {
                throw std::invalid_argument("Animation target must be a unique local channel");
            }

            if (std::ranges::any_of(target->properties,
                                    [&](const property_binding& route)
                                    {
                                        return route.binding.target == track.property;
                                    }) ||
                std::ranges::any_of(target->item_properties,
                                    [&](const item_property_binding& route)
                                    {
                                        return route.binding.target == track.property;
                                    }))
            {
                throw std::invalid_argument(
                    "Animation track targets a property owned by an MVVM binding");
            }

            if ((ui::paint_color_slot(track.property) && !target->color_key.empty()) ||
                (track.property >= ui::property::material_red &&
                 track.property <= ui::property::material_alpha &&
                 !target->material_color_key.empty()))
            {
                throw std::invalid_argument("Animation color channel is owned by a palette key");
            }
        }

        animation_time previous{};
        std::uint32_t order = 0;
        for (const auto& marker : clip.markers)
        {
            mvvm::validate_text(marker.name, 128);
            if (marker.time < previous || marker.time > clip.duration || marker.id != ++order ||
                marker.name.empty() || marker.target > animation_event_target::audio ||
                (marker.target == animation_event_target::script && !source.script))
            {
                throw std::invalid_argument("Invalid or unordered animation event key");
            }

            previous = marker.time;
        }
    }
}
} // namespace atlas::ui_content::detail
