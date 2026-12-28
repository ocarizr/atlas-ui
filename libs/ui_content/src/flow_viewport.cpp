/** @file @brief Parent-first mapped layout and closed owner phases for composed Flow UI. */
#include "flow_viewport_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cmath>

namespace atlas::ui_content
{
namespace
{
/// @brief Reject invalid deltas before integral animation-clock conversion can overflow.
std::optional<animation_time> elapsed(float seconds)
{
    const auto nanos = static_cast<long double>(seconds) * 1'000'000'000.L;
    if (!std::isfinite(seconds) || seconds < 0 ||
        nanos >= static_cast<long double>(animation_time::max().count()))
    {
        return std::nullopt;
    }

    return animation_time{static_cast<animation_time::rep>(nanos)};
}
} // namespace

/// @brief Reuse application engines and optional diagnostics on the input owner.
flow_viewport::flow_viewport(flow_manager& flow, ui::layout_engine& layout, ui::paint_engine& paint,
                             diagnostics::services sinks)
    : impl_{std::make_unique<impl>(flow, layout, paint, std::move(sinks))}
{
}

flow_viewport::~flow_viewport() = default; ///< No borrowed presentation survives a frame.

/// @brief Invisible hosts suspend input without destroying the submenu's independent model.
bool flow_viewport::impl::activate(layer& entry, std::uint64_t frame, float seconds)
{
    auto& view = *entry.item.view;
    if (!entry.item.input)
    {
        if (input_sessions.erase(entry.source.session()) && view.input().statistics().frame < frame)
        {
            const auto focused = view.input().focused();
            if (focused.generation)
            {
                bookmarks[std::string{entry.item.screen}] = view.authored_id(focused);
            }

            return view.begin_models(frame) && view.input().suspend(frame) && view.synchronize() &&
                   view.tree().apply(view.tree().commands().seal());
        }

        return true;
    }

    input_sessions.insert(entry.source.session());
    if (!view.begin_models(frame) ||
        !view.input().begin_frame(frame, entry.source, entry.geometry, seconds) ||
        !view.synchronize())
    {
        return false;
    }

    flow.restore_focus(view);
    view.restore_generated_focus();
    return static_cast<bool>(view.input().process({}));
}

/// @brief Open matching owner frames, then choose the frontmost eligible keyboard scope.
bool flow_viewport::impl::begin(std::uint64_t frame, float seconds)
{
    const auto delta = elapsed(seconds);
    if (!delta)
    {
        return false;
    }

    std::erase_if(input_sessions,
                  [&](auto id)
                  {
                      return std::ranges::none_of(layers,
                                                  [&](const auto& entry)
                                                  {
                                                      return entry.source.session() == id;
                                                  });
                  });
    for (auto& entry : layers)
    {
        entry.item.view->advance_animation(*delta);
        if (!activate(entry, frame, seconds))
        {
            return false;
        }
    }

    const auto top = std::find_if(layers.rbegin(), layers.rend(),
                                  [](const auto& entry)
                                  {
                                      return entry.item.input;
                                  });
    if (top == layers.rend())
    {
        keyboard.clear();
        front.clear();
        return true;
    }

    const bool new_front = front != top->item.screen;
    front = top->item.screen;
    const auto selected =
        std::ranges::find_if(layers,
                             [&](const auto& entry)
                             {
                                 return entry.item.input && entry.item.screen == keyboard;
                             });
    const auto last = static_cast<std::size_t>(std::distance(layers.begin(), top.base()) - 1);
    focus(new_front || selected == layers.end()
              ? last
              : static_cast<std::size_t>(selected - layers.begin()));
    return true;
}

/// @brief Complete every serial producer before publishing tree commands.
bool flow_viewport::impl::finish()
{
    for (auto& layer : layers)
    {
        if (!layer.item.input)
        {
            continue;
        }

        auto& view = *layer.item.view;
        if (!view.input().tick() || !view.synchronize() || !view.input().late_tick() ||
            !view.input().end_frame())
        {
            return false;
        }

        view.dispatch_animation_events();
        if (!view.synchronize())
        {
            return false;
        }

        view.publish_animation();
        if (!view.tree().apply(view.tree().commands().seal()))
        {
            return false;
        }
    }

    return true;
}

/// @brief Finish every opened input session even if a script or action fails.
std::optional<std::vector<ui::paint_quad>>
flow_viewport::frame(std::uint64_t frame, ui::layout_rect bounds,
                     std::span<const ui::input_event> events, const flow_frame_options& options)
{
    diagnostics::operation_measurement scope{impl_->sinks, {"ui.flow.viewport", "ui.content"}};
    if (events.size() > 256 || !ui::validate_input_events(events) || !impl_->arrange(bounds))
    {
        scope.fail();
        return std::nullopt;
    }

    impl_->viewport = bounds;
    impl_->routed = impl_->begin(frame, options.delta_seconds);
    if (impl_->routed)
    {
        impl_->accessibility_begin(options);
        for (const auto& event : events)
        {
            impl_->accessibility_route(event, options);
            if (!impl_->routed)
            {
                break;
            }
        }

        if (impl_->routed)
        {
            impl_->accessibility_capture(options);
        }
    }

    if (!impl_->routed || !impl_->finish())
    {
        for (auto& layer : impl_->layers)
        {
            auto& view = *layer.item.view;
            if (!view.input().statistics().closed &&
                (!view.input().suspend(frame + 1) ||
                 !view.tree().apply(view.tree().commands().seal())))
            {
                diagnostics::write(impl_->sinks, diagnostics::log_level::warning,
                                   "ui.flow.viewport", "Input cleanup failed");
            }
        }

        impl_->layers.clear();
        scope.fail();
        return std::nullopt;
    }

    if (!impl_->arrange(bounds))
    {
        scope.fail();
        return std::nullopt;
    }

    std::vector<ui::paint_quad> result;
    for (const auto& layer : impl_->layers)
    {
        const auto packet = impl_->paint.calculate(layer.source, layer.geometry);
        if (!packet.status())
        {
            scope.fail();
            return std::nullopt;
        }

        for (auto quad : packet.quads())
        {
            quad.clip = ui::intersect_clip(quad.clip, layer.bounds);
            if (quad.clip.width <= 0 || quad.clip.height <= 0)
            {
                continue;
            }

            for (auto& vertex : quad.vertices)
            {
                vertex.color[3] *= layer.opacity;
            }

            result.push_back(quad);
        }

        if (options.collect_text)
        {
            options.collect_text(*layer.item.view, layer.geometry, layer.bounds, layer.opacity,
                                 result.size());
        }
    }

    impl_->layers.clear();
    return result;
}
} // namespace atlas::ui_content
