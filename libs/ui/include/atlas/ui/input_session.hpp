/**
 * @file
 * @brief Owner-thread input routing and ordered lifecycle over immutable presentation geometry.
 */
#pragma once
#include <atlas/input/input_system.hpp>
#include <atlas/ui/accessibility.hpp>
#include <atlas/ui/drag_drop.hpp>
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui/focus_navigation.hpp>
#include <atlas/ui/text_box.hpp>

namespace atlas::ui
{
namespace detail
{
class input_edit; ///< Private bounded staging helper.
} // namespace detail
/// @brief Platform adapters and replay supply logical viewport coordinates and semantic key IDs.
enum class input_kind : std::uint8_t
{
    pointer_move,   ///< Primary-pointer movement.
    pointer_down,   ///< Primary-button press.
    pointer_up,     ///< Primary-button release; capture ends after routing.
    pointer_cancel, ///< Cancel capture without clearing keyboard focus.
    pointer_leave,  ///< Pointer left the viewport; capture can continue.
    key_down,       ///< Semantic key press, routed to focus.
    key_up,         ///< Semantic key release, routed to focus.
    action,         ///< Semantic action routed to focus.
    window_blur,    ///< Release capture, hover and focus after activation/input loss.
    text_input,     ///< Committed Unicode scalar in key.
    pointer_scroll  ///< Signed wheel notches at position; positive values advance toward the end.
};

struct input_event
{
    input_kind kind = input_kind::pointer_move; ///< Validated before any batch callbacks.
    layout_point position{}; ///< Logical viewport coordinates; may lie outside the viewport.
    std::uint32_t key = 0;   ///< Host-defined semantic identifier, not a native SDK type.
    std::optional<input::action_event> action{}; ///< Present only for semantic action packets.
    layout_point
        scroll{}; ///< Wheel notches; zero for other packets. One notch is 40 logical units.
}; ///< Value-only, replayable primary-pointer/key packet; no platform or device ownership.

/// @brief Validate a complete replay batch before any view can receive callbacks or mutations.
frame_status validate_input_events(std::span<const input_event> events);

/// @brief Direct lifecycle events and routed input share one serial handler interface.
enum class event_kind : std::uint8_t
{
    start,          ///< First active participation, attempted once.
    enable,         ///< Transition to effective enabled state.
    disable,        ///< Transition away from effective enabled state.
    end,            ///< Start once, enable/disable transitions, end once.
    process_input,  ///< Before raw packets in the input stage.
    tick,           ///< Normal serial update production.
    late_tick,      ///< Serial production after the tick work boundary.
    end_frame,      ///< Ordered system stages.
    pointer_move,   ///< Primary-pointer motion routed through hierarchy.
    pointer_down,   ///< Primary-button press routed through hierarchy.
    pointer_up,     ///< Primary-button release routed through hierarchy.
    pointer_cancel, ///< Primary-pointer routing.
    pointer_enter,  ///< Direct geometric hover entry.
    pointer_leave,  ///< Direct geometric hover exit.
    capture_lost,   ///< Direct state notifications.
    key_down,       ///< Press routed to current focus.
    key_up,         ///< Release routed to current focus.
    focus_gained,   ///< Direct focus acquisition.
    focus_lost,     ///< Keyboard routing and focus transitions.
    action,         ///< Semantic action received from the reusable input library.
    ensure_visible, ///< Bubble a focus-reveal request.
    pointer_scroll, ///< Signed wheel input routed under the pointer, independently from capture.
    activate,       ///< Semantic activation without manufacturing physical pointer input.
    drag_prepare,   ///< Source may supply an immutable payload.
    drag_started,   ///< Pointer capture transferred to a drag.
    drag_query,     ///< Pure destination policy query.
    drag_enter,     ///< Destination became current.
    drag_over,      ///< Destination remains current.
    drag_leave,     ///< Destination no longer current.
    drag_drop,      ///< Transfer requested; application must confirm.
    drag_completed, ///< Application committed the transfer.
    drag_cancelled  ///< No transfer committed.
};

/// @brief Direct notifications and the three ordered hierarchy routing phases.
enum class route_phase : std::uint8_t
{
    direct,  ///< Lifecycle and state notifications.
    capture, ///< Root toward target's parent.
    target,  ///< Original destination.
    bubble   ///< Parent toward root, or an ancestor focus-reveal request.
}; ///< Painter order determines the hit; hierarchy determines its route.

struct routed_event
{
    event_kind kind;            ///< Semantic notification.
    route_phase phase;          ///< Delivery stage.
    element_handle target;      ///< Original destination, including generation/session.
    element_handle current;     ///< Handler receiving this delivery.
    layout_point position;      ///< Logical viewport coordinates.
    layout_point local;         ///< Inverse-transformed position relative to the original border.
    layout_rect target_bounds;  ///< Frozen viewport hull of the target for focus reveal.
    layout_rect current_bounds; ///< Frozen viewport hull of the receiving element.
    layout_rect clip;           ///< Receiving element's intersected ancestor clip.
    std::uint32_t key = 0;      ///< Semantic key identifier from the input packet.
    std::uint64_t frame = 0;    ///< Increasing owner-selected frame identity.
    float delta_seconds = 0;    ///< Finite nonnegative frame delta.
    bool target_alive = false;  ///< Cleanup can refer to an already removed identity.
    std::optional<input::action_event>
        action{};                     ///< Copied semantic payload, independent of devices.
    layout_point scroll{};            ///< Copied signed wheel notches.
    std::optional<drag_event> drag{}; ///< Owned drag metadata, present only on drag notifications.
}; ///< Borrowed only for callback duration; copying this value is safe.

struct event_response
{
    bool stop = false;            ///< Stop the current route after this handler.
    bool capture_pointer = false; ///< Capture to current on pointer-down only.
    bool release_pointer = false; ///< Release current capture from a pointer route.
    bool focus = false;           ///< Focus current if configured focusable.
    bool blur = false;            ///< Clear keyboard focus.
    drag_payload offer{};         ///< Optional replacement from drag_prepare only.
    drag_acceptance acceptance = drag_acceptance::defer; ///< drag_query policy.
    drag_operation operation = drag_operation::none;     ///< Optional negotiated query choice.
    bool rejected = false; ///< Fail this frame and discard unsealed work on a rejected callback.
}; ///< Direct notifications ignore responses; ensure-visible honors only stop.

/// @brief Retained adapter for native behavior and future Lua dispatch.
class input_handler
{
  public:
    virtual ~input_handler() = default; ///< Retained through callback/cleanup delivery.
    /// @brief Produce bounded commands; heavy work belongs to later joined phases.
    virtual event_response on_event(const routed_event& event, command_buffer& commands) = 0;
    ///< Produce bounded commands on the owner; expensive work belongs to later joined phases.
};

struct interaction_options
{
    bool enabled = true;    ///< A disabled registration also disables its descendants.
    bool hit_test = true;   ///< Own border participates even without a painted background.
    bool focusable = false; ///< Explicit programmatic/response focus eligibility.
}; ///< Sparse registration policy, independent of geometry and widget type.

struct input_limits
{
    std::size_t max_nodes = 65536;     ///< Captured presentation bound, at most 65536.
    std::size_t max_bindings = 1024;   ///< Registered handlers including pending retirement.
    std::size_t max_events = 256;      ///< Validated input packets per frame, at most 4096.
    std::size_t max_route_depth = 64;  ///< Maximum registered target ancestry, at most 65536.
    std::size_t max_callbacks = 65536; ///< Includes lifecycle/route/state deliveries per frame.
    std::size_t max_navigation_candidates = 1048576; ///< Per-frame candidate visit budget.
}; ///< Metadata and command/scheduler allocations have separate accounting.

/// @brief Last admitted frame and callback attempts, excluding arbitrary handler allocations.
struct input_statistics
{
    std::uint64_t frame = 0;   ///< Last admitted frame.
    std::size_t events = 0;    ///< Input packets consumed in order.
    std::size_t callbacks = 0; ///< Callback attempts, including one that throws.
    bool closed = true;        ///< End-frame or shutdown completed.
    bool failed = false;       ///< Further dispatch waits for a newer begin-frame or shutdown.
    frame_status status{};     ///< First failure of the active input frame.
    std::size_t navigation_candidates = 0; ///< Cumulative visits across this frame.
};

/// @brief Optional semantic actions for list navigation; zero leaves an operation unmapped.
struct scroll_navigation_actions
{
    input::action_id previous = 0; ///< Previous eligible item in layout order.
    input::action_id next = 0;     ///< Next eligible item in layout order.
    input::action_id first = 0;    ///< First eligible item.
    input::action_id last = 0;     ///< Last eligible item.
};

class input_session
{
  public:
    explicit input_session(element_tree& tree, input_limits limits = {},
                           std::shared_ptr<std::pmr::memory_resource> memory = {},
                           diagnostics::services destinations = {}); ///< Borrow a live owner tree.
    ~input_session(); ///< Owner-only, no implicit callbacks; explicit shutdown delivers cleanup.
    input_session(const input_session&) = delete;            ///< One serial interaction owner.
    input_session& operator=(const input_session&) = delete; ///< Never alias mutable state.
    /// @brief Observe each accepted change and transaction commit during owner routing.
    frame_status observe_text(std::function<void(element_handle, std::string_view, bool)> observer);
    frame_status format_text(element_handle target,
                             const text_box_style& style); ///< Style selection or typing.
    frame_status format_paragraph(element_handle target,
                                  paragraph_style style); ///< Style selected paragraphs.
    frame_status configure_text_box(
        element_handle target, const text_box_options& options,
        std::shared_ptr<const std::string> font = {}); ///< Attach to a registered leaf.
    const text_box*
    find_text_box(element_handle target) const; ///< Borrow live presentation and notifications.
    frame_status
    bind(element_handle target, std::shared_ptr<input_handler> handler,
         interaction_options options = {}); ///< Between frames; retain handler ownership.
    frame_status configure(element_handle target,
                           interaction_options options); ///< Between frames only.
    frame_status configure_scroll_navigation(
        scroll_navigation_actions actions); ///< Between-frame semantic input mappings.
    /// @brief Configure optional keyboard and global semantic navigation between frames.
    frame_status configure_navigation(focus_navigation_actions actions = {}, bool keyboard = true);
    ///< Opt into keys and/or globally mapped semantic focus requests between frames.
    frame_status
    configure_keyboard_activation(bool enabled = true); ///< Opt-in Enter/Space release policy.
    /// @brief Set sparse explicit/blocked destinations and ordered traversal metadata.
    frame_status configure_navigation(element_handle target,
                                      const focus_navigation_options& options);
    ///< Set sparse explicit destinations, blocked directions and ordered focus policy.
    /// @brief Configure a search group and optional group-targeted semantic actions.
    frame_status configure_navigation_scope(element_handle root,
                                            focus_navigation_scope options = {});
    ///< Configure a bounded group and optional independent next/previous actions.
    frame_status
    reset_navigation_scope(element_handle root); ///< Restore enclosing/root automatic policy.
    /// @brief Move focus during an open owner frame without synthesizing activation.
    [[nodiscard]] bool navigate(focus_direction direction, element_handle scope = {});
    ///< Move focus during an open frame; never synthesize activation.
    frame_status configure_accessibility(element_handle target,
                                         accessible_element value); ///< Between frames.
    frame_status
    reset_accessibility(element_handle target); ///< Omit a decorative or no-longer-semantic node.
    [[nodiscard]] std::vector<accessibility::node>
    accessibility_nodes(accessibility_view view = {},
                        const accessible_text& resolve = {}) const; ///< Owner capture.
    frame_status process_accessibility(std::span<const accessibility::request> requests,
                                       element_handle modal_root = {}); ///< Open input phase.
    frame_status configure_drag_source(element_handle target,
                                       drag_source_options options); ///< Between frames.
    frame_status configure_drop_target(element_handle target,
                                       drop_target_options options); ///< Between frames.
    frame_status reset_drag_source(element_handle target); ///< Remove a source at a boundary.
    frame_status reset_drop_target(element_handle target); ///< Remove a destination at a boundary.
    frame_status
    unbind(element_handle target); ///< Retire at next begin-frame, with disable/end cleanup.
    /// @brief Prepare matching geometry, begin commands, then start/enable registered handlers.
    frame_status begin_frame(std::uint64_t frame, const element_snapshot& source,
                             const layout_snapshot& geometry, float delta_seconds = 0);
    ///< Prepare matching geometry, begin the tree's command frame, then start/enable handlers.
    frame_status process(std::span<const input_event> events); ///< Exactly once, before tick.
    /// @brief Append routed packets before tick, sharing the original frame/event budget.
    frame_status process_more(std::span<const input_event> events);
    frame_status tick(); ///< Broadcast after input; callers can join work between serial stages.
    frame_status late_tick(); ///< Broadcast after tick and any caller-owned sync point.
    frame_status
    end_frame(); ///< Broadcast after late tick; caller seals/applies remaining commands.
    frame_status focus(element_handle target); ///< During an open frame; empty clears focus.
    frame_status ensure_visible(
        element_handle target); ///< Queue immediate minimal reveal through scroll ancestors.
    frame_status scroll_by(
        element_handle viewport,
        layout_point delta); ///< Queue logical-unit scrolling, including semantic gamepad actions.
    [[nodiscard]] bool can_focus(element_handle target) const; ///< Check current input eligibility.

    [[nodiscard]] frame_status initialization() const noexcept
    {
        return initialization_;
    } ///< Rejected policy admits no work.

    [[nodiscard]] std::optional<element_handle>
    try_focused() const; ///< Empty for denied observations.
    [[nodiscard]] std::optional<std::vector<accessibility::node>> try_accessibility_nodes(
        accessibility_view view = {},
        const accessible_text& resolve = {}) const; ///< Empty on invalid semantic publication.
    element_handle focused() const;                 ///< Owner-only observation outside callbacks.
    std::uint64_t session_id() const; ///< Stable tree namespace, independent of focus/slot reuse.
    [[nodiscard]] std::optional<element_handle>
    try_captured() const;                              ///< Empty for denied capture observation.
    element_handle captured() const;                   ///< Primary-pointer capture, or empty.
    element_handle hovered() const;                    ///< Geometric hover, independent of capture.
    element_handle hit_test(layout_point point) const; ///< Half-open bounds and ancestor clips.
    frame_status
    shutdown(std::uint64_t frame); ///< New terminal command frame; disable/end exactly once.
    frame_status
    suspend(std::uint64_t frame);        ///< Release interaction and disable until the next frame.
    input_statistics statistics() const; ///< Serial owner observation.
  private:
    friend class drag_drop_session;  ///< Window domain borrows checked input phases.
    friend class detail::input_edit; ///< Prepare recycling without publishing partial handlers.
    frame_status process_packets(std::span<const input_event> events,
                                 bool append); ///< Shared preflight.
    frame_status close_lifecycle(std::uint64_t frame,
                                 bool terminal); ///< Shared suspension and teardown.
    frame_status initialization_{};              ///< Failure at policy or storage admission.
    class impl; ///< Bounded handlers, immutable presentation and owner lifecycle state.
    std::unique_ptr<impl> impl_; ///< Tree and services must outlive synchronous calls.
}; ///< No private pool, blocking worker or callbacks from jobs into mutable session state.
} // namespace atlas::ui
