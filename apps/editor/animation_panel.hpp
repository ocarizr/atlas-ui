/** @file @brief Owner-local animation timeline and transport for the Designer dock. */
#pragma once
#include "editor_text_field.hpp"
#include "panels.hpp"
#include <atlas/ui_renderer/paint_renderer.hpp>
#include <map>

namespace atlas::editor
{
/// @brief Widget-local animation controls and transient Designer playback.
class animation_panel
{
  public:
    /// @brief Compose the visible clip list and timeline within the dock.
    void append(panel_plan& plan, ui::layout_rect dock, document_session& session);
    /// @brief Resolve one editor command in the active document.
    void execute(std::string_view action, document_session& session);
    /// @brief Consume timeline gestures and forward the remaining input in order.
    bool input(std::span<const input::event> events, std::vector<input::event>& forwarded,
               document_session& session, float density, const editor_clipboard& clipboard);
    bool tick(document_session& session, bool visible);    ///< Advance preview while visible.
    bool maximized(const document_session& session) const; ///< Active owner's expansion state.
    void toggle_maximized(document_session& session); ///< Change the transient dock arrangement.
    void forget(std::uint64_t document);              ///< Retire view state when a session closes.

  private:
    /// @brief The editor currently shown beside the clip list.
    enum class detail : std::uint8_t
    {
        timeline, ///< Ruler and scrollable tracks.
        channels, ///< Add a channel on the selected element.
        key,      ///< Edit a scalar key and interpolation.
        event,    ///< Edit a named event marker.
        clip      ///< Edit clip identity, timing and trigger.
    };

    /// @brief View-only state retained by stable clip identity.
    struct clip_view
    {
        ui_content::animation_time time{}; ///< Preview clock position.
        std::size_t track = 0;             ///< Selected scalar track or event row.
        std::string channel_element;       ///< Stable target ID, empty for the event row.
        ui::property channel_property = ui::property::opacity; ///< Selected scalar on that target.
        std::size_t key = 0;                                   ///< Selected key on that row.
        std::size_t scroll = 0;                                ///< First visible track.
        std::size_t channel = 0;                               ///< First visible channel choice.
        bool posed = false;             ///< Whether the preview holds a sampled pose.
        bool playing = false;           ///< Advance on visible owner ticks.
        bool backwards = false;         ///< Current traversal direction.
        bool bounce = false;            ///< Continue alternating at an endpoint.
        bool audition = false;          ///< Display crossed event markers.
        detail page = detail::timeline; ///< Current editor pane.
        std::string last_event;         ///< Latest marker displayed by the monitor.
    };

    /// @brief View state shared across workspace switches for one open document.
    struct document_view
    {
        std::string clip;            ///< Selected authored clip ID.
        std::size_t clip_scroll = 0; ///< First visible clip.
        bool maximized = false;      ///< Temporary expansion of the bottom dock.
        std::map<std::string, clip_view, std::less<>> views; ///< Per-clip view history.
        ui::element_handle preview_owner{}; ///< Detect replacement of the preview tree.
        std::string preview_clip;           ///< Clip currently applied to that tree.
    };

    /// @brief Reflection is valid while the immutable shader revision is resident.
    struct material_reflection
    {
        std::weak_ptr<const std::string> source; ///< Shader revision without a residency lease.
        ui::material_kind kind;                  ///< ABI used by the shader.
        std::vector<ui_renderer::material_parameter> parameters; ///< Names by stable slot.
        std::string error; ///< Reflection diagnostic for the channel picker.
    };

    document_view& state(document_session& session); ///< Switch the transient interaction owner.
    void pose(document_session& session, document_view& owner,
              clip_view& view); ///< Sample silently.

    /// @brief Retain the selected clip when its removal would invalidate references.
    void erase_clip(document_session& session, document_view& owner);
    /// @brief Publish one validated edit of the selected clip.
    bool edit(document_session& session,
              const std::function<void(ui_content::authored_animation&)>& change);
    void edit_field(std::string_view field, document_session& session); ///< Stage a text draft.
    bool commit_field(document_session& session); ///< Apply a single field transaction.
    void execute_key_action(std::string_view action, document_session& session); ///< Edit a row.

    /// @brief Insert a validated animation track before changing timeline selection.
    void add_channel(std::string_view action, document_session& session, clip_view& view,
                     std::size_t next_track);
    /// @brief Handle clip list selection, creation and scrolling.
    bool execute_clip_list(std::string_view action, document_session& session,
                           document_view& owner);
    /// @brief Apply scalar and event key mutations.
    void edit_keys(std::string_view action, document_session& session, clip_view& view,
                   const ui_content::animation_clip& clip);
    /// @brief Cache aliases by immutable shader source and UI material ABI.
    const material_reflection* reflect_channels(document_session& session,
                                                std::string_view element);
    /// @brief Keep a track's name consistent with its shader and animation picker.
    std::string track_label(const ui_content::authored_animation& clip, std::size_t index,
                            document_session& session);
    void seek_pointer(document_session& session, float x); ///< Snap a ruler gesture to clip time.
    /// @brief Apply wheel or ruler input within its observed viewport.
    bool route_pointer(const input::event& event, ui::layout_point point, document_session& session,
                       bool has_clip);
    /// @brief Compose the channel picker or the selected clip, scalar key or event editor.
    void append_details(panel_plan& plan, ui::layout_rect area, document_session& session,
                        const ui_content::authored_animation& clip, clip_view& view);
    /// @brief List available local property channels and reflected shader aliases.
    void append_channel_picker(panel_plan& plan, ui::layout_rect area, document_session& session,
                               const ui_content::authored_animation& clip, clip_view& view);
    /// @brief Lay out editing controls for the selected scalar key or event.
    void append_key_details(panel_plan& plan, ui::layout_rect area,
                            const ui_content::animation_clip& clip, clip_view& view);
    /// @brief Arrange visible track rows and group overlapping key markers.
    void append_tracks(panel_plan& plan, ui::layout_rect area,
                       const ui_content::authored_animation& clip, clip_view& view,
                       document_session& session);
    std::map<std::uint64_t, document_view> documents_; ///< Nonreused document identities.
    std::uint64_t owner_ = 0;                      ///< Owner of the active transient interaction.
    ui::layout_rect tracks_{};                     ///< Wheel-responsive track window.
    ui::layout_rect ruler_{};                      ///< Pointer scrubbing bounds in logical units.
    ui::layout_rect list_{};                       ///< Clip list scrolling bounds.
    std::chrono::steady_clock::time_point tick_{}; ///< Last visible preview tick.
    std::optional<input::device_identity> scrubbing_; ///< Pointer captured by the ruler.
    input::text_entry draft_ =
        input::text_entry::bounded<128>();         ///< Current committed-text buffer.
    std::string field_;                            ///< Draft destination in the selected pane.
    std::string error_;                            ///< Rejected draft diagnostic.
    std::vector<material_reflection> reflections_; ///< Aliases for resident shader revisions.
    std::string reflection_error_; ///< Compile or reflection message for the picker.
    bool control_ = false;         ///< Held clipboard/navigation modifier.
    bool shift_ = false;           ///< Held selection modifier.
};
} // namespace atlas::editor
