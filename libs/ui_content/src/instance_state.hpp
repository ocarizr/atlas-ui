/** @file @brief Lifetime order and per-context subscriptions for the authored UI owner. */
#pragma once
#include "generation_runtime.hpp"
#include "model_sources.hpp"
#include "tree_build.hpp"
#include <set>

namespace atlas::ui_content
{
namespace detail
{
class material_sources;                                   ///< Instance-local material resolver.
inline constexpr std::uint64_t animation_producer = 2;    ///< Reserved before model producer IDs.
inline constexpr std::size_t max_animation_players = 16;  ///< Maximum concurrent animation layers.
inline constexpr std::size_t max_animation_events = 4096; ///< Maximum undrained notifications.

/// @brief Resolved contribution from one layer to one animated property.
struct animation_contribution
{
    ui::element_handle target; ///< Exact live generation.
    ui::property field;        ///< Numeric channel.
    ui::property_value base;   ///< Value underlying the stack.
    double value;              ///< Absolute sample or additive delta.
    float weight;              ///< Mix coefficient.
    std::size_t order;         ///< Stable position in the sorted layers.
    bool additive;             ///< Sample is relative to first key.
    bool release;              ///< Omit the retired layer's sample.
    bool hold; ///< A cancelled exclusive layer leaves its previously published pose.
};
} // namespace detail

/// @brief The input adapter dies before the domain and subscriptions before models/tree.
class instance::impl
{
  public:
    impl(const document& source, const construction& options,
         detail::model_map admitted); ///< Construct a private candidate.

    /// @brief Compile and retain one reverse-write token for the authored target property.
    struct bound_property
    {
        ui_mvvm::binding_session* session; ///< Borrowed from this instance's owned sessions.
        ui_mvvm::binding_handle token;     ///< Owner-local binding identity.
    };

    /// @brief Playback references the original generation even if a tree slot is later reused.
    struct resolved_track
    {
        ui::element_handle target;       ///< Exact tree identity.
        ui::property property;           ///< Previously validated scalar property.
        std::vector<animation_key> keys; ///< Owned, validated curve.
        ui::property_value base{};       ///< Captured value underneath the concurrent layers.
    };

    /// @brief A single owner clock composes one active clip per instance.
    struct playback
    {
        animation_time duration;            ///< Positive upper bound.
        animation_repeat repeat;            ///< Once or loop.
        std::vector<resolved_track> tracks; ///< Stable authored order.
        animation_time position{};          ///< Normalized elapsed time.
        bool dirty = true;                  ///< Current sample awaits admission.
        bool completed = false;             ///< Completion edge awaits consumption.
    };

    /// @brief Timing and lifetime state for a typed concurrent player.
    struct player
    {
        animation_handle handle;               ///< Stable identity and tie-breaker.
        playback clip;                         ///< Resolved tracks and current time.
        animation_options options;             ///< Composition and traversal policy.
        animation_time end;                    ///< Resolved upper endpoint.
        std::vector<animation_marker> markers; ///< Ordered lookups by clip time.
        std::uint32_t remainder = 0;           ///< Subnanosecond rate remainder in hundredths.
        bool paused = false;                   ///< User pause.
        bool retired = false;                  ///< Terminal or cancelled layer awaits publication.
        bool cancelled = false; ///< Hold last applied pose on cancellation unless restoring.
        bool started = false;   ///< A delayed layer has reached its first sample.
        bool entry_markers =
            true; ///< Only unseeked starts deliver authored keys at the entry edge.
        std::optional<entry_ticket> entry{}; ///< Retires with its placement generation.
    };

    /// @brief Pre-resolved channels and scratch retained across state changes.
    struct state_group
    {
        std::vector<resolved_track> channels; ///< Generation-checked targets.
        std::vector<animation_pose> poses;    ///< Fixed destination poses by index.
        std::vector<float> source;            ///< Captured displayed values in channel order.
        animation_transition transition;      ///< Reusable timing and easing.
        std::optional<std::size_t> selected;  ///< Last requested destination.
        animation_time position{};            ///< Local cross-fade clock.
        bool dirty = false;                   ///< Current pose awaits admission.
    };

    playback resolve(const instance& view, animation_clip& clip, animation_repeat repeat,
                     const std::optional<entry_ticket>& entry = {}); ///< Validate all targets.
    /// @brief Resolve one layer against live and earlier candidate layers without publishing it.
    player prepare_player(const instance& view, animation_clip clip, animation_options options,
                          std::optional<entry_ticket> entry, std::span<const player> staged);
    void retire_detached_animations();            ///< Drop layers from retired placements.
    player* find_player(animation_handle handle); ///< Reject foreign and retired handles.
    bool advance_players(animation_time elapsed); ///< Advance concurrent clocks on the owner.
    bool advance_player(player& active, animation_time elapsed); ///< Advance one player.
    /// @brief Traverse intervals after the startup and reduced-motion policies are applied.
    bool advance_traversals(player& active, animation_time remaining);
    /// @brief Queue authored markers at the current entry endpoint.
    bool queue_entry_markers(const player& active);
    bool queue_event(animation_event event); ///< Bounded owner notification queue.
    void collect_layers();                   ///< Resolve the ordered set of active contributions.
    bool publish_players();                  ///< Compose complete samples before command admission.
    void advance_states(animation_time elapsed); ///< Advance transitions after clips succeed.
    void collect_state_writes();   ///< Append resolved state samples to command scratch.
    bool admit_animation_writes(); ///< Preflight the complete batch before queueing writes.
    bool select_state(state_group& group, std::size_t pose); ///< Retarget using allocated scratch.
    /// @brief Track palette admission before exposing an instance.
    bool admitted_{};
    bool bind_palette(const document& source,
                      std::shared_ptr<ui::palette_context> context); ///< Resolve once.
    void synchronize_palette(); ///< Publish changed colors without touching layout.
    bool palette_base(ui::element_handle target, ui::property field,
                      float value); ///< Retain animated output.

    /// @brief Sparse resolved tint dependency; no per-frame source string lookup.
    struct palette_binding
    {
        ui::element_handle target;                ///< Exact tree generation.
        std::optional<ui::palette_slot> paint;    ///< Optional paint tint slot.
        std::optional<ui::palette_slot> material; ///< Optional material tint slot.
    };

    ui::element_tree tree;                ///< First constructed and last released.
    detail::elements elements;            ///< Authored IDs resolved into this tree only.
    detail::model_map models;             ///< Named independent instances.
    std::vector<std::string> model_order; ///< Authored model ordering for frame/flush phases.
    std::map<std::string, std::unique_ptr<ui_mvvm::binding_session>, std::less<>>
        bindings; ///< Observers.
    std::map<std::pair<std::uint32_t, ui::property>, bound_property>
        properties;                                                 ///< Reverse writes.
    std::map<std::string, assets::asset_ref, std::less<>> textures; ///< Persistent texture refs.
    std::map<assets::asset_ref, streaming::read_stamp> material_dependencies; ///< Mounted inputs.
    std::vector<material_shader_source> material_shaders; ///< Custom materials for GPU admission.
    std::shared_ptr<scripting::domain> domain; ///< Shared owner interpreter, created on demand.
    std::pmr::vector<event_action>
        events;                        ///< Stable declarations shared by preflight and handlers.
    ui::input_session input;           ///< Releases all retained element handlers first.
    diagnostics::services diagnostics; ///< Optional composition and frame instrumentation.
    presentation_options presentation; ///< Retained authored type and popup defaults.
    std::optional<playback> animation; ///< Clock and resolved tracks owned by this instance.
    std::vector<player> players;       ///< Bounded live clips in creation order.
    std::map<std::string, state_group, std::less<>> animation_states; ///< Named state groups.
    std::set<std::pair<std::uint32_t, ui::property>> state_channels;  ///< Exclusive state channels.
    std::map<std::string, animation_clip, std::less<>> named_animations; ///< Reusable definitions.
    std::optional<scripting::instance_handle> widget_behavior; ///< Owner of script event keys.
    std::function<void(const animation_event&)> dispatch_animation_event; ///< Host cue bridge.
    std::vector<animation_event> animation_events; ///< Pending owner notifications.
    std::vector<std::pair<mvvm::view_model*, mvvm::subscription>>
        animation_routes;                                         ///< Model registrations.
    std::vector<detail::animation_contribution> animation_layers; ///< Reused sampled scratch.
    std::vector<ui::property_write> animation_writes; ///< Reused validated command scratch.
    std::uint64_t animation_sequence = 0;             ///< Monotonic source of player identities.
    bool reduced_motion = false;                      ///< Host policy for concurrent playback.
    std::shared_ptr<ui::palette_context>
        palette; ///< Explicit owner selection, retained by instance.
    std::vector<palette_binding> palette_bindings;       ///< Bounded by authored element capacity.
    std::shared_ptr<const ui::palette> palette_snapshot; ///< Last applied immutable colors.
    std::unique_ptr<detail::generation_runtime>
        generated; ///< Dies before input/model/tree borrowers.

  private:
    /// @brief Prepare the optional widget script in this isolated domain.
    bool bind_widget(const document& source, const construction& options,
                     std::set<assets::asset_id>& registered);
    /// @brief Resolve a node's referenced material and texture.
    bool bind_material(const element& node, ui::element_handle target,
                       detail::material_sources& materials, const construction& options);
    bool bind_elements(const document& source, const construction& options); ///< Wire each ID.
    bool bind_properties(const element& node, ui::element_handle target); ///< Resolve field names.
};
} // namespace atlas::ui_content
