/** @file @brief Widget-owned timeline edits and isolated runtime player. */
#include "document_session.hpp"
#include <algorithm>
#include <atlas/ui/material.hpp>

namespace atlas::editor
{
/// @brief Stage a private authored candidate before updating the preview and history.
void document_session::edit_animations(
    const std::function<void(std::vector<ui_content::authored_animation>&)>& edit)
{
    auto candidate = document();
    edit(candidate.animations);
    publish_edit(std::move(candidate), std::string{selected()});
}

/// @brief Apply the shared player's sample to a new frame in the isolated tree.
void document_session::publish_animation_preview()
{
    auto& tree = preview_->tree();
    tree.commands().begin_frame(++animation_frame_);
    preview_->publish_animation();
    tree.apply(tree.commands().seal());
}

/// @brief Keep one restore-capable player for the selected clip and preview generation.
void document_session::seek_animation_preview(std::string_view clip,
                                              ui_content::animation_time time)
{
    if (animation_clip_ != clip || !preview_->animation_position(animation_preview_))
    {
        clear_animation_preview();
        animation_preview_ = preview_->start_named_animation(
            clip, {.repeat = ui_content::animation_repeat::ping_pong, .restore = true});
        animation_clip_ = clip;
    }

    preview_->seek_animation(animation_preview_, time);
    publish_animation_preview();
}

/// @brief Release the active preview layer and restore its captured channels.
void document_session::clear_animation_preview()
{
    if (preview_->animation_position(animation_preview_))
    {
        preview_->cancel_animation(animation_preview_);
        publish_animation_preview();
    }

    (void)preview_->take_animation_events();
    animation_preview_ = {};
    animation_clip_.clear();
}

/// @brief Advance the same owner clock as runtime playback.
std::vector<ui_content::animation_event>
document_session::advance_animation_preview(ui_content::animation_time delta)
{
    preview_->advance_animation(delta);
    publish_animation_preview();
    return preview_->take_animation_events();
}

/// @brief Change playback direction without recomputing the current pose.
void document_session::reverse_animation_preview()
{
    preview_->reverse_animation(animation_preview_);
}

/// @brief Offer only live scalar channels that the selected element can animate.
std::vector<ui::property> document_session::animation_channels(std::string_view id) const
{
    const auto node = std::ranges::find(document().elements, id, &ui_content::element::id);
    std::vector<ui::property> result;
    if (node == document().elements.end() || node->widget)
    {
        return result;
    }

    for (unsigned index = 0; index <= static_cast<unsigned>(ui::property::paint_alpha); ++index)
    {
        const auto field = static_cast<ui::property>(index);
        if ((ui::paint_color_slot(field) && !node->color_key.empty()) ||
            (field >= ui::property::material_red && field <= ui::property::material_alpha &&
             !node->material_color_key.empty()))
        {
            continue;
        }

        try
        {
            (void)preview_->animation_value(id, field);
        }
        catch (const std::logic_error&)
        {
            // A missing preview dependency or binding ownership makes the channel unavailable.
            continue;
        }

        result.push_back(field);
    }

    return result;
}

/// @brief Read the sampled scalar or seed a new automatic dimension at zero.
float document_session::animation_value(std::string_view id, ui::property field) const
{
    const auto value = preview_->animation_value(id, field);
    if (const auto* scalar = std::get_if<float>(&value))
    {
        return *scalar;
    }

    return 0.F;
}
} // namespace atlas::editor
