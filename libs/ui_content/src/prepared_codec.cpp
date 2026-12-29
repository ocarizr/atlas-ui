/** @file @brief Version and integrity envelope for typed UI binary content. */
#include "accessibility_content.hpp"
#include "animation_document.hpp"
#include "document_validation.hpp"
#include "drag_content.hpp"
#include "generation_xml.hpp"
#include "prepared_generation.hpp"
#include "prepared_navigation.hpp"
#include "prepared_palette.hpp"
#include "prepared_ui_fields.hpp"
#include "prepared_versions.hpp"
#include <algorithm>
#include <atlas/mvvm_content/detail/prepared_definition.hpp>
#include <atlas/mvvm_content/detail/prepared_wire.hpp>

namespace atlas::ui_content
{
namespace
{
/// @brief Atlas UI prepared signature.
constexpr mvvm_content::detail::signature magic{std::byte{'A'}, std::byte{'U'}, std::byte{'I'},
                                                std::byte{'P'}};
constexpr std::uint16_t wire_version = 2; ///< Add the embedded ViewModel definition table.

/// @brief Base appearance and inline overrides share the same wire fields.
template <class Archive> void style_fields(Archive& format, ui::text_box_style& style)
{
    format.fields(style.family, style.fallback, style.size, style.weight, style.italic,
                  style.underline, style.strike);
    for (auto& channel : style.color)
    {
        format.field(channel);
    }

    format.choice(style.alignment, ui::paragraph_alignment::end);
}

/// @brief Version 20 extends the existing field with bounded typed ranges.
template <class Archive> void rich_fields(Archive& format, ui::rich_text& rich)
{
    format.sequence(rich.runs, 4096,
                    [](auto& record, ui::text_run& run)
                    {
                        record.fields(run.start, run.length);
                        style_fields(record, run.style);
                    });
    format.sequence(rich.paragraphs, 4097,
                    [](auto& record, ui::paragraph_style& paragraph)
                    {
                        record.choice(paragraph.alignment, ui::paragraph_alignment::end);
                        record.field(paragraph.spacing);
                    });
}

/// @brief Version 21 keeps override presence separate from the literal values.
template <class Archive> void binding_fields(Archive& format, text_style_binding& link)
{
    detail::reference(format, link.source);
    format.field(link.field);
    const auto mask = [](auto& record, std::uint32_t& bits)
    {
        record.field(bits);
    };
    format.sequence(link.runs, 4096, mask);
    format.sequence(link.paragraphs, 4097, mask);
}

/// @brief Append optional fields in the same order as each document's elements.
template <bool Reading>
void serialize_text_boxes(detail::binary<Reading>& archive, prepared_view& source, bool rich,
                          bool presets)
{
    const auto write = [&](document& view)
    {
        for (auto& node : view.elements)
        {
            archive.optional(node.text_box,
                             [rich, presets](auto& format, text_box_definition& box)
                             {
                                 auto& options = box.options;
                                 auto& style = options.style;
                                 format.fields(options.value, options.placeholder,
                                               options.multiline, options.wrap, options.read_only,
                                               options.disabled);
                                 style_fields(format, style);
                                 format.optional(box.font, detail::reference);
                                 if (presets)
                                 {
                                     format.optional(box.preset,
                                                     [](auto& record, text_style_binding& link)
                                                     {
                                                         binding_fields(record, link);
                                                     });
                                 }

                                 if (rich)
                                 {
                                     format.optional(options.rich,
                                                     [](auto& record, ui::rich_text& value)
                                                     {
                                                         rich_fields(record, value);
                                                     });
                                 }
                             });
        }
    };
    write(source.view);
    for (auto& widget : source.widgets)
    {
        write(widget.value);
    }
}

/// @brief Check extensions across the root and every reusable widget definition.
template <class Predicate> bool any_document(const prepared_view& source, Predicate predicate)
{
    return predicate(source.view) || std::ranges::any_of(source.widgets,
                                                         [&](const auto& widget)
                                                         {
                                                             return predicate(widget.value);
                                                         });
}

/// @brief Animation and script extensions include the preceding wire tables.
bool has_animations(const prepared_view& source)
{
    return any_document(source,
                        [](const auto& view)
                        {
                            return !view.animations.empty();
                        });
}

/// @brief A script inside a widget requires the behavior table.
bool has_scripts(const prepared_view& source)
{
    return any_document(source,
                        [](const auto& view)
                        {
                            return view.script.has_value();
                        });
}

/// @brief Include fields in both direct views and prepared widget tables.
unsigned text_box_version(const prepared_view& source)
{
    unsigned version = 0;
    const auto inspect = [&](const document& view)
    {
        for (const auto& node : view.elements)
        {
            if (node.text_box)
            {
                const auto& box = *node.text_box;
                version = std::max(version, box.preset ? 21U : box.options.rich ? 20U : 19U);
            }
        }
    };
    inspect(source.view);
    for (const auto& widget : source.widgets)
    {
        inspect(widget.value);
    }

    return version;
}

/// @brief Include text bindings on the root and widgets.
bool has_text_bindings(const prepared_view& source)
{
    return any_document(source,
                        [](const auto& view)
                        {
                            return detail::has_text_bindings(view);
                        });
}

/// @brief Preserve literal paint overrides and semantic palette keys.
bool has_palette_keys(const document& view)
{
    return std::ranges::any_of(view.elements,
                               [](const element& node)
                               {
                                   return !node.color_key.empty() ||
                                          !node.material_color_key.empty();
                               });
}

/// @brief Collection-bearing models select the v12 table and preceding extension fields.
bool has_collection_models(const prepared_view& source)
{
    return std::ranges::any_of(source.models,
                               [](const auto& model)
                               {
                                   return model.value &&
                                          !model.value->describe().collections.empty();
                               });
}

/// @brief Retain exact typed ViewModel schema construction in all prepared versions.
template <bool Reading>
void serialize_models(detail::binary<Reading>& format, prepared_view& source, bool collections)
{
    format.sequence(source.models, detail::max_models,
                    [collections](auto& archive, prepared_model_record& record)
                    {
                        detail::reference(archive, record.source);
                        mvvm::definition definition;
                        if constexpr (!Reading)
                        {
                            if (!record.value)
                            {
                                archive.reject();
                                return;
                            }

                            definition = record.value->describe();
                        }

                        mvvm_content::detail::prepared_definition(archive, definition, collections);
                        if constexpr (Reading)
                        {
                            if (!archive.error())
                            {
                                auto compiled = mvvm::try_compile(definition);
                                if (!compiled.has_value())
                                {
                                    archive.reject();
                                    return;
                                }

                                record.value = std::move(*compiled.value_if());
                            }
                        }
                    });
}

/// @brief Encode the typed UI and its exact catalog closure in v2 field order.
template <bool Reading>
void serialize(detail::binary<Reading>& format, prepared_view& source, bool presentation,
               bool events, bool scrollbars, bool grids, bool navigation, bool accessibility,
               bool drag, bool collections)
{
    detail::reference(format, source.source);
    format.sequence(source.dependencies, detail::max_prepared_dependencies,
                    [](auto& archive, prepared_dependency& entry)
                    {
                        detail::reference(archive, entry.source);
                        archive.field(entry.revision);
                    });
    format.sequence(source.materials, detail::max_prepared_materials,
                    detail::material_record_fields);
    serialize_models(format, source, collections);
    format.sequence(source.view.models, detail::max_models,
                    [](auto& archive, model_context& model)
                    {
                        archive.field(model.name);
                        detail::reference(archive, model.source);
                    });
    if (grids)
    {
        format.sequence(source.view.elements, detail::max_elements,
                        detail::prepared_grid_element_fields);
    }
    else
    {
        format.sequence(source.view.elements, detail::max_elements,
                        detail::prepared_element_fields);
    }

    if (presentation)
    {
        format.choice(source.view.presentation.type, assets::asset_type::widget);
        auto& policy = source.view.presentation.popup;
        format.fields(policy.modal, policy.dismiss_outside, policy.dismiss_back);
    }

    if (events)
    {
        for (auto& node : source.view.elements)
        {
            format.sequence(node.events, 64,
                            [](auto& archive, event_action& event)
                            {
                                archive.choice(event.event, authored_event::focus_exit);
                                archive.fields(event.action, event.context, event.screen,
                                               event.route, event.input_action, event.region);
                                archive.sequence(event.arguments, 32,
                                                 mvvm_content::detail::prepared_scalar);
                            });
        }
    }

    if (scrollbars)
    {
        for (auto& node : source.view.elements)
        {
            format.optional(node.scrollbar,
                            [](auto& archive, scrollbar_link& link)
                            {
                                archive.field(link.viewport);
                                archive.choice(link.axis, ui::scroll_axis::vertical);
                                archive.fields(link.minimum_thumb, link.hide_when_zero);
                                for (auto& color : link.color)
                                {
                                    archive.field(color);
                                }
                            });
        }
    }

    if (navigation)
    {
        detail::prepared_navigation(format, source.view);
    }

    if (accessibility)
    {
        detail::prepared_accessibility(format, source.view);
    }

    if (drag)
    {
        detail::prepared_drag(format, source.view);
    }
}

/// @brief Widget documents share the containing view's deduplicated schema and material tables.
template <class Archive> void serialize_widgets(Archive& format, prepared_view& source)
{
    format.sequence(source.widgets, 64,
                    [](auto& archive, prepared_widget_record& widget)
                    {
                        prepared_view entry;
                        if constexpr (!Archive::reading)
                        {
                            entry.source = widget.source;
                            entry.view = widget.value;
                        }

                        serialize(archive, entry, true, true, true, true, true, true, true, true);
                        detail::palette_fields(archive, entry.view);
                        detail::prepared_generation_fields(archive, entry.view);
                        if constexpr (Archive::reading)
                        {
                            if (!entry.dependencies.empty() || !entry.materials.empty() ||
                                !entry.models.empty())
                            {
                                archive.reject();
                                return;
                            }

                            widget.source = entry.source;
                            widget.value = std::move(entry.view);
                        }
                    });
}

/// @brief Version 16 appends behavior data for the view and each embedded widget in table order.
template <class Archive> void serialize_widget_behaviors(Archive& format, prepared_view& source)
{
    const auto serialize_behavior = [&](document& view)
    {
        format.optional(view.script,
                        [](auto& archive, widget_behavior& content)
                        {
                            detail::reference(archive, content.script.source);
                            archive.field(content.script.model);
                            archive.sequence(content.events, 64,
                                             [](auto& item, widget_event_route& route)
                                             {
                                                 item.field(route.model);
                                                 item.field(route.event);
                                                 item.field(route.handler);
                                             });
                        });
    };
    serialize_behavior(source.view);
    for (auto& widget : source.widgets)
    {
        serialize_behavior(widget.value);
    }
}

/// @brief Preserve the legacy wire feature ladder independently from newer content extensions.
template <class Archive> void serialize_animations(Archive& format, prepared_view& source)
{
    const auto serialize_document = [&](document& view)
    {
        format.sequence(
            view.animations, detail::max_animation_clips,
            [](auto& archive, authored_animation& animation)
            {
                archive.fields(animation.id, animation.name, animation.trigger_model,
                               animation.trigger_action);
                auto duration = animation.clip.duration.count();
                archive.field(duration);
                animation.clip.duration = animation_time{duration};
                archive.sequence(animation.clip.tracks, detail::max_animation_tracks,
                                 [](auto& tracks, animation_track& track)
                                 {
                                     tracks.fields(track.element, track.property);
                                     tracks.sequence(track.keys, detail::max_animation_keys,
                                                     [](auto& keys, animation_key& key)
                                                     {
                                                         auto time = key.time.count();
                                                         keys.fields(time, key.value, key.curve,
                                                                     key.controls[0],
                                                                     key.controls[1]);
                                                         key.time = animation_time{time};
                                                     });
                                 });
                archive.sequence(animation.clip.markers, detail::max_animation_markers,
                                 [](auto& events, animation_marker& event)
                                 {
                                     auto time = event.time.count();
                                     events.fields(time, event.id, event.name, event.target);
                                     event.time = animation_time{time};
                                 });
            });
    };
    serialize_document(source.view);
    for (auto& widget : source.widgets)
    {
        serialize_document(widget.value);
    }
}

/// @brief Preserve the legacy wire feature ladder independently from newer content extensions.
std::uint16_t base_encoding_version(const document& source)
{
    const bool presentation = source.presentation.type != assets::asset_type::ui;
    const bool events = std::ranges::any_of(source.elements,
                                            [](const auto& v)
                                            {
                                                return !v.events.empty();
                                            });
    const bool scroll =
        std::ranges::any_of(source.elements,
                            [](const auto& node)
                            {
                                return std::holds_alternative<ui::scroll_layout>(node.panel);
                            });
    const bool scrollbars = std::ranges::any_of(
        source.elements,
        [](const auto& node)
        {
            return node.scrollbar.has_value() ||
                   std::ranges::any_of(node.actions,
                                       [](const auto& action)
                                       {
                                           return action.binding.event ==
                                                  ui::event_kind::pointer_scroll;
                                       });
        });
    const bool grids = std::ranges::any_of(
        source.elements,
        [](const auto& node)
        {
            return std::holds_alternative<ui::grid_layout>(node.panel) || node.grid.has_value();
        });
    return grids          ? std::uint16_t{7}
           : scrollbars   ? std::uint16_t{6}
           : scroll       ? std::uint16_t{5}
           : events       ? std::uint16_t{4}
           : presentation ? std::uint16_t{3}
                          : wire_version;
}

/// @brief Check when a view needs the prepared drag extension.
bool has_drag_routes(const document& source)
{
    return std::ranges::any_of(source.elements,
                               [](const auto& node)
                               {
                                   return node.drag_source || node.drop_target ||
                                          std::ranges::any_of(node.actions,
                                                              [](const auto& route)
                                                              {
                                                                  return route.binding.event >
                                                                         ui::event_kind::activate;
                                                              });
                               });
}

/// @brief Check when a view needs the prepared accessibility extension.
bool has_accessibility_routes(const document& source)
{
    return std::ranges::any_of(source.elements,
                               [](const auto& node)
                               {
                                   return node.accessible.has_value() || node.decorative ||
                                          std::ranges::any_of(node.actions,
                                                              [](const auto& route)
                                                              {
                                                                  return route.binding.event ==
                                                                         ui::event_kind::activate;
                                                              });
                               });
}

/// @brief Reject fields whose wire version predates their owning extension.
bool validate_legacy_extensions(const prepared_view& result, std::uint16_t version)
{
    if (version < 17 && has_text_bindings(result))
    {
        return false;
    }

    if (version < 5 && std::ranges::any_of(
                           result.view.elements,
                           [](const auto& node)
                           {
                               return std::holds_alternative<ui::scroll_layout>(node.panel);
                           }))
    {
        return false;
    }

    if (version < 9 && std::ranges::any_of(
                           result.view.elements,
                           [](const auto& node)
                           {
                               return std::ranges::any_of(node.actions,
                                                          [](const auto& route)
                                                          {
                                                              return route.binding.event ==
                                                                     ui::event_kind::activate;
                                                          });
                           }))
    {
        return false;
    }

    if (version < 10 && std::ranges::any_of(
                            result.view.elements,
                            [](const auto& node)
                            {
                                return std::ranges::any_of(node.actions,
                                                           [](const auto& route)
                                                           {
                                                               return route.binding.event >
                                                                      ui::event_kind::activate;
                                                           });
                            }))
    {
        return false;
    }

    return true;
}
} // namespace

/// @brief Write a deterministic envelope around the validated prepared descriptors.
std::optional<std::vector<std::byte>> try_encode_prepared(const prepared_view& source)
{
    if (!detail::validate_prepared(source))
    {
        return std::nullopt;
    }

    auto copy = source;
    detail::binary<false> payload;
    const auto base = base_encoding_version(source.view);
    const bool presentation = base >= 3;
    const bool events = base >= 4;
    const bool scroll = base >= 5;
    const bool scrollbars = base >= 6;
    const bool grids = base >= 7;
    const auto text_version = text_box_version(source);
    const bool boxes = text_version >= 19;
    const bool rich = text_version >= 20;
    const bool presets = text_version >= 21;
    const bool animations = boxes || has_animations(source);
    const bool text = has_text_bindings(source);
    const bool behavior = animations || text || has_scripts(source);
    const bool placements = behavior || detail::has_widget_instances(source.view);
    const bool generation =
        behavior || detail::has_generation(source.view) || !source.widgets.empty();
    const bool virtualized = detail::has_virtual_generation(source.view);
    const bool collections = generation || has_collection_models(source);
    const bool palettes = collections || has_palette_keys(source.view);
    const bool drag = palettes || has_drag_routes(source.view);
    const bool accessibility = drag || has_accessibility_routes(source.view);
    const bool navigation =
        accessibility || source.view.focus_input.has_value() ||
        std::ranges::any_of(source.view.elements,
                            [](const auto& node)
                            {
                                return node.focus.has_value() || node.focus_scope.has_value();
                            });
    serialize(payload, copy, presentation || events || scroll || scrollbars || grids || navigation,
              events || scroll || scrollbars || grids || navigation,
              scrollbars || grids || navigation, grids || navigation, navigation, accessibility,
              drag, collections);
    if (palettes)
    {
        detail::palette_fields(payload, copy.view);
    }

    if (generation)
    {
        detail::prepared_generation_fields(payload, copy.view);
        serialize_widgets(payload, copy);
    }

    if (virtualized || placements)
    {
        detail::prepared_virtualization_fields(payload, copy.view);
    }

    if (placements)
    {
        detail::prepared_widget_instances(payload, copy.view);
    }

    if (behavior)
    {
        serialize_widget_behaviors(payload, copy);
    }

    if (animations)
    {
        serialize_animations(payload, copy);
    }

    if (boxes)
    {
        serialize_text_boxes(payload, copy, rich, presets);
    }

    // The extensions were introduced in this order, starting with wire version 3.
    const std::array extensions{presentation, events,        scroll,     scrollbars, grids,
                                navigation,   accessibility, drag,       palettes,   collections,
                                generation,   virtualized,   placements, behavior,   text,
                                animations,   boxes,         rich,       presets};
    const auto latest = std::ranges::find(extensions.rbegin(), extensions.rend(), true);
    const auto version =
        static_cast<std::uint16_t>(wire_version + (latest.base() - extensions.begin()));
    auto sealed = mvvm_content::detail::try_seal_prepared(payload, magic, version);
    if (!sealed.has_value())
    {
        return std::nullopt;
    }

    return std::move(*sealed.value_if());
}

/// @brief Refuse incomplete, incompatible or corrupt envelopes before decoding any fields.
std::optional<prepared_view> try_decode_prepared(std::span<const std::byte> bytes)
{
    const auto envelope = mvvm_content::detail::open_prepared(bytes, magic, wire_version, 21);
    if (!envelope.has_value())
    {
        return std::nullopt;
    }

    const auto version = detail::prepared_version(bytes);
    detail::binary<true> archive{envelope};
    prepared_view result;
    serialize(archive, result, version >= 3, version >= 4, version >= 6, version >= 7, version >= 8,
              version >= 9, version >= 10, version >= 12);
    if (version >= 11)
    {
        detail::palette_fields(archive, result.view);
    }

    if (version >= 13)
    {
        detail::prepared_generation_fields(archive, result.view);
        serialize_widgets(archive, result);
    }

    if (version >= 14)
    {
        detail::prepared_virtualization_fields(archive, result.view);
    }

    if (version >= 15)
    {
        detail::prepared_widget_instances(archive, result.view);
    }

    if (version >= 16)
    {
        serialize_widget_behaviors(archive, result);
    }

    if (version >= 18)
    {
        serialize_animations(archive, result);
    }

    if (version >= 19)
    {
        serialize_text_boxes(archive, result, version >= 20, version >= 21);
    }

    if (!archive.exhausted() || !validate_legacy_extensions(result, version) ||
        !detail::validate_prepared(result))
    {
        return std::nullopt;
    }

    return result;
}
} // namespace atlas::ui_content
