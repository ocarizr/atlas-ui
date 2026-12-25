/** @file @brief Compose XML and Lua using the shared UI runtime and explicit owner phases. */
#include "tool_panel.hpp"
#include "editor_theme.hpp"
#include "tool_palette.hpp"
#include <algorithm>
#include <limits>
#include <utility>

namespace atlas::editor
{
/// @brief Load through the origin mount and register host commands before Lua executes.
tool_panel::tool_panel(const tool_entry& source, bool shell, const diagnostics::services& sinks,
                       std::shared_ptr<ui::palette_context> palette)
    : mailbox_{std::make_shared<tool_mailbox>(shell)}
{
    if (!source.storage)
    {
        return;
    }

    const std::array services{
        scripting::service_definition{"editor.command", {mvvm::value_type::text}, {}, mailbox_}};
    const ui_content::construction options{
        .storage = *source.storage,
        .diagnostics = sinks,
        .services = services,
        .palette = palette ? std::move(palette)
                           : std::make_shared<ui::palette_context>(editor_preset("dark"))};
    const auto loaded = ui_content::load(source.reference, options);
    const auto colors = options.palette->snapshot();
    if (!loaded || !colors || !validate_tool_palette(*loaded, *colors))
    {
        return;
    }

    const auto& document = *loaded;
    palette_ = options.palette;
    if (document.elements.size() > 256)
    {
        return;
    }

    for (const auto& element : document.elements)
    {
        if (element.texture)
        {
            return;
        }
    }

    view_ = ui_content::instance::build(document, options);
    if (!view_)
    {
        return;
    }

    for (const auto& element : document.elements)
    {
        const auto& material = view_->tree().paint(view_->find(element.id)).material;
        if (material && material->shader != 0)
        {
            view_.reset();
            return;
        }
    }

    view_->input().configure_keyboard_activation();
    if (!document.focus_input)
    {
        view_->input().configure_navigation();
    }

    for (const auto& element : document.elements)
    {
        if (!element.caption.empty())
        {
            labels_.emplace_back(view_->find(element.id), element.caption);
        }
    }
}

/// @brief Release the Lua owner before its retained editor command service.
tool_panel::~tool_panel() = default;

/// @brief Visibility hides both pixels and semantics while preserving the authored shell instance.
bool tool_panel::region_visible(std::string_view id, bool visible)
{
    auto& tree = view_->tree();
    const auto target = view_->find(id);
    if (!target.generation)
    {
        return visible;
    }

    if (tree.requested(target).visible != visible)
    {
        return tree.commands().set(target, ui::property::visible, visible,
                                   std::numeric_limits<std::uint64_t>::max()) &&
               tree.apply(tree.commands().seal());
    }

    return true;
}

/// @brief Resolve an authored integration slot after layout publication.
ui::layout_rect tool_panel::area(std::string_view id) const
{
    const auto found = geometry_.find(view_->find(id));
    if (!found)
    {
        return {};
    }

    return found->bounds;
}

/// @brief Apply inherited visibility and clipping before publishing the authored caption.
void tool_panel::append_labels(std::vector<control>& target) const
{
    const auto& tree = view_->tree();
    for (const auto& [node, text] : labels_)
    {
        const auto bounds = geometry_.find(node);
        if (!bounds)
        {
            continue;
        }

        auto clip = ui::intersect_clip(bounds->bounds, geometry_.viewport());
        for (auto parent = node; parent.generation != 0; parent = tree.parent(parent))
        {
            if (!tree.requested(parent).visible)
            {
                clip.width = 0;
                break;
            }

            if (tree.paint(parent).clip)
            {
                if (const auto geometry = geometry_.find(parent))
                {
                    clip = ui::intersect_clip(clip, geometry->bounds);
                }
            }
        }

        if (clip.width > 0 && clip.height > 0)
        {
            target.push_back({clip, {0, 0, 0, 0}, text});
        }
    }
}

/// @brief Refresh immutable geometry and paint on the editor owner.
ui::paint_snapshot tool_panel::paint(ui::layout_rect bounds, ui::layout_engine& layout,
                                     ui::paint_engine& painter)
{
    view_->refresh_palette();
    auto& tree = view_->tree();
    if (palette_revision_ != palette_->revision())
    {
        const auto snapshot = tree.snapshot();
        for (const auto& link : snapshot.scrollbars())
        {
            auto style = link.style;
            const auto colors = palette_->snapshot();
            style.color = chrome_color(*colors, "control");
            tree.set_scrollbar(link.target, style);
        }

        palette_revision_ = palette_->revision();
    }

    geometry_ = layout.update(tree, bounds);
    if (view_->measure_generated(geometry_))
    {
        geometry_ = layout.update(tree, bounds);
    }

    source_ = tree.snapshot();
    if (frame_ == 1 && dispatch({}, 1).changed)
    {
        geometry_ = layout.update(tree, bounds);
        source_ = tree.snapshot();
    }

    return painter.calculate(source_, geometry_);
}

/// @brief Install startup subscriptions before routing the first pointer event.
tool_input_result tool_panel::dispatch(std::span<const input::event> events, float density)
{
    const auto status = bridge_.collect(events, density);
    if (status != input::input_status::ok)
    {
        return {{}, false, status};
    }

    if (!ui::validate_input_events(bridge_.values()))
    {
        return {{}, false, input::input_status::invalid_action};
    }

    const auto phase = begin_input(!events.empty());
    if (!phase || !view_->input().process_more(bridge_.values()))
    {
        return {{}, false, input::input_status::invalid_action};
    }

    return finish_input();
}

/// @brief All visible panels remain in their input phase while a window gesture is routed.
std::optional<tool_command_phase> tool_panel::begin_input(bool accepting)
{
    auto& input = view_->input();
    ++frame_;
    if (!view_->begin_models(frame_) || !input.begin_frame(frame_, source_, geometry_))
    {
        return {};
    }

    view_->restore_generated_focus();
    if (!view_->synchronize())
    {
        return {};
    }

    tool_command_phase phase{mailbox_, accepting};
    if (!input.process({}))
    {
        return {};
    }

    return phase;
}

/// @brief Retain the original successful model/command publication boundary.
tool_input_result tool_panel::finish_input()
{
    auto& input = view_->input();
    auto& tree = view_->tree();
    if (!input.tick() || !input.late_tick() || !input.end_frame() || !view_->synchronize())
    {
        return {{}, false, input::input_status::invalid_action};
    }

    const auto generated = view_->generated_revision();
    bool changed = tree.commands().pending() != 0;
    const auto batch = tree.commands().seal();
    if (!validate_tool_palette_commands(batch))
    {
        return {{}, false, input::input_status::invalid_action};
    }

    if (!tree.apply(batch) || !view_->synchronize_generated())
    {
        return {{}, false, input::input_status::invalid_action};
    }

    changed |= generated != view_->generated_revision();
    return {mailbox_->publish(), changed};
}

/// @brief The composition root borrows this owner without exposing Lua state.
ui::input_session& tool_panel::input()
{
    return view_->input();
}
} // namespace atlas::editor
