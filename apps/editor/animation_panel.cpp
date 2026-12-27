/** @file @brief Timeline commands and playback state retained by document and clip. */
#include "animation_panel.hpp"
#include <algorithm>
#include <utility>

namespace atlas::editor
{
namespace
{
using namespace std::chrono_literals;
using namespace ui_content;

/// @brief Find a stable clip ID in the active source.
auto find_clip(const document& source, std::string_view id)
{
    return std::ranges::find(source.animations, id, &authored_animation::id);
}

} // namespace

/// @brief Choose the active view and retire transient gestures when ownership changes.
animation_panel::document_view& animation_panel::state(document_session& session)
{
    if (owner_ != session.identity())
    {
        owner_ = session.identity();
        field_.clear();
        error_.clear();
        scrubbing_.reset();
        tick_ = {};
    }

    return documents_[owner_];
}

/// @brief Look up expansion without creating document state.
bool animation_panel::maximized(const document_session& session) const
{
    const auto found = documents_.find(session.identity());
    return found != documents_.end() && found->second.maximized;
}

/// @brief Toggle expansion for this document alone.
void animation_panel::toggle_maximized(document_session& session)
{
    auto& owner = state(session);
    owner.maximized = !owner.maximized;
}

/// @brief Drop a closed document's selection, drafts and preview bookkeeping.
void animation_panel::forget(std::uint64_t document)
{
    documents_.erase(document);
    if (owner_ == document)
    {
        owner_ = 0;
    }
}

/// @brief Apply the stored playhead to the current preview generation.
void animation_panel::pose(document_session& session, document_view& owner, clip_view& view)
{
    const auto root = session.preview_element(session.document().elements.front().id);
    const bool replaced = root != owner.preview_owner || owner.preview_clip != owner.clip;
    const auto& clip = find_clip(session.document(), owner.clip)->clip;
    view.time = std::min(view.time, clip.duration);
    if (clip.tracks.empty() && clip.markers.empty())
    {
        view.playing = view.posed = false;
        return;
    }

    if (!session.seek_animation_preview(owner.clip, view.time))
    {
        error_ = "Animation preview unavailable";
        view.posed = view.playing = false;
        return;
    }

    if (replaced && view.backwards)
    {
        if (!session.reverse_animation_preview())
        {
            error_ = "Animation preview unavailable";
            view.posed = view.playing = false;
            return;
        }
    }

    owner.preview_owner = root;
    owner.preview_clip = owner.clip;
    view.posed = true;
}

/// @brief Publish the selected clip edit through document history.
bool animation_panel::edit(document_session& session,
                           const std::function<void(authored_animation&)>& change)
{
    auto& owner = state(session);
    if (!session.edit_animations(
            [&](auto& clips)
            {
                auto& clip = *std::ranges::find(clips, owner.clip, &authored_animation::id);
                change(clip);
            }))
    {
        error_ = "Invalid animation edit";
        return false;
    }

    owner.views.at(owner.clip).playing = false;
    return true;
}

/// @brief Play the already posed clip only while its owner is visible in the Designer.
bool animation_panel::tick(document_session& session, bool visible)
{
    auto& owner = state(session);
    const auto now = std::chrono::steady_clock::now();
    const auto previous = std::exchange(tick_, visible ? now : decltype(tick_){});
    if (!visible)
    {
        scrubbing_.reset();
        field_.clear();
        list_ = tracks_ = ruler_ = {};
        return false;
    }

    const auto clip = find_clip(session.document(), owner.clip);
    if (clip == session.document().animations.end())
    {
        return false;
    }

    auto& view = owner.views[clip->id];
    const auto root = session.preview_element(session.document().elements.front().id);
    const bool replaced = view.posed && root != owner.preview_owner;
    if (replaced)
    {
        pose(session, owner, view);
    }

    if (!view.playing || previous == decltype(tick_){} || now == previous)
    {
        return replaced;
    }

    const auto distance = view.backwards ? view.time : clip->clip.duration - view.time;
    if (distance == animation_time{})
    {
        if (!session.reverse_animation_preview())
        {
            error_ = "Animation preview unavailable";
            view.posed = view.playing = false;
            return true;
        }

        view.backwards = !view.backwards;
        return true;
    }

    const auto delta =
        std::min(std::chrono::duration_cast<animation_time>(now - previous), distance);
    const auto events = session.advance_animation_preview(delta);
    if (!events)
    {
        view.posed = view.playing = false;
        error_ = "Animation preview failed";
        return true;
    }

    for (const auto& event : *events)
    {
        if (view.audition && event.kind == animation_event_kind::marker)
        {
            view.last_event = event.name;
        }
    }

    view.time += view.backwards ? -delta : delta;
    if (delta == distance)
    {
        view.backwards = !view.backwards;
        view.playing = view.bounce;
    }

    return true;
}

/// @brief Route clip-list commands before resolving the active clip.
bool animation_panel::execute_clip_list(std::string_view action, document_session& session,
                                        document_view& owner)
{
    const auto& source = session.document();
    if (action.starts_with("clip/"))
    {
        const auto selected = find_clip(source, action.substr(5));
        if (selected == source.animations.end())
        {
            return true;
        }

        owner.views[owner.clip].playing = false;
        if (!session.clear_animation_preview())
        {
            error_ = "Unable to restore animation preview";
            return true;
        }

        owner.preview_clip.clear();
        owner.clip = selected->id;
        auto& view = owner.views[owner.clip];
        if (view.posed)
        {
            pose(session, owner, view);
        }

        return true;
    }

    if (action == "list-up" || action == "list-down")
    {
        owner.clip_scroll += action == "list-down" ? 1 : 0;
        owner.clip_scroll -= action == "list-up" && owner.clip_scroll ? 1 : 0;
        return true;
    }

    const auto selected = find_clip(source, owner.clip);
    if (action == "new" || (action == "duplicate" && selected != source.animations.end()))
    {
        authored_animation clip{"", "", {1s, {}}};
        if (action == "duplicate")
        {
            clip.clip = selected->clip;
            clip.name = selected->name.empty() ? selected->id : selected->name;
            clip.name = path_excerpt(std::move(clip.name), 55) + " copy";
        }

        for (std::size_t index = 1; clip.id.empty(); ++index)
        {
            auto id = "clip_" + std::to_string(index);
            if (find_clip(source, id) == source.animations.end())
            {
                clip.id = std::move(id);
            }
        }

        if (!session.edit_animations(
                [&](auto& clips)
                {
                    clips.push_back(clip);
                }))
        {
            error_ = "Invalid animation clip";
            return true;
        }

        owner.clip = clip.id;
        owner.views.erase(owner.clip);
        owner.clip_scroll = session.document().animations.size() - 1;
        return true;
    }

    return false;
}

/// @brief Apply transport, list and detail commands to the current owner.
void animation_panel::execute(std::string_view action, document_session& session)
{
    auto& owner = state(session);
    field_.clear();
    error_.clear();
    if (action == "clear-message")
    {
        if (const auto view = owner.views.find(owner.clip); view != owner.views.end())
        {
            view->second.last_event.clear();
        }

        return;
    }

    if (execute_clip_list(action, session, owner))
    {
        return;
    }

    const auto& source = session.document();
    const auto selected = find_clip(source, owner.clip);
    if (selected == source.animations.end())
    {
        return;
    }

    auto& view = owner.views[owner.clip];
    const auto& clip = selected->clip;
    if (action.starts_with("field/"))
    {
        edit_field(action.substr(6), session);
    }
    else if (action == "delete")
    {
        erase_clip(session, owner);
    }
    else if (action == "play")
    {
        const bool playing = view.playing;
        pose(session, owner, view);
        view.playing = view.posed && !playing;
        tick_ = std::chrono::steady_clock::now();
    }
    else if (action == "stop")
    {
        if (!session.clear_animation_preview())
        {
            error_ = "Unable to restore animation preview";
            return;
        }

        owner.preview_clip.clear();
        view.time = {};
        view.playing = view.posed = view.backwards = false;
    }
    else if (action == "reverse")
    {
        pose(session, owner, view);
        if (view.posed)
        {
            if (!session.reverse_animation_preview())
            {
                error_ = "Animation preview unavailable";
                view.posed = view.playing = false;
                return;
            }

            view.backwards = !view.backwards;
        }
    }
    else if (action == "bounce" || action == "audition")
    {
        auto& enabled = action == "bounce" ? view.bounce : view.audition;
        enabled = !enabled;
        view.last_event.clear();
    }
    else if (action == "begin" || action == "end")
    {
        view.playing = false;
        view.time = action == "begin" ? animation_time{} : clip.duration;
        pose(session, owner, view);
    }
    else if (action == "channels" || action == "timeline" || action == "clip-settings")
    {
        view.page = action == "channels"        ? detail::channels
                    : action == "clip-settings" ? detail::clip
                                                : detail::timeline;
    }
    else if (action == "up" || action == "down")
    {
        auto& offset = view.page == detail::channels ? view.channel : view.scroll;
        offset += action == "down" ? 1 : 0;
        offset -= action == "up" && offset ? 1 : 0;
    }
    else
    {
        execute_key_action(action, session);
    }
}

/// @brief Retain the selected clip when its removal would invalidate references.
void animation_panel::erase_clip(document_session& session, document_view& owner)
{
    if (!session.edit_animations(
            [&](auto& clips)
            {
                std::erase_if(clips,
                              [&](const auto& item)
                              {
                                  return item.id == owner.clip;
                              });
            }))
    {
        error_ = "Could not remove clip";
        return;
    }

    owner.clip.clear();
}
} // namespace atlas::editor
