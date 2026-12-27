# Input actions and device adapters

`atlas::input` is a reusable owner-thread library. It depends on diagnostics and
does not depend on a window, UI tree, renderer, scheduler or application. Its
public headers contain no native SDK types. Windows message normalization lives
under `libs/platform/windows/input/` and is selected by the existing CMake
platform/integration flags. The window forwards native messages to that adapter;
it does not own action mappings or dispatch application listeners.

## Actions, contexts and bindings

An **action** expresses intent, such as confirm or navigate. It has a stable
nonzero ID and a button, scalar or two-dimensional value. A **context** is a
priority-ordered mapping of physical controls to actions. A **binding** selects a
device family/control and optionally one device instance or event source.
Configuration and diagnostic names are copied; immutable processors are retained.

```cpp
using atlas::input::input_status;
atlas::input::input_system input{{}, diagnostics};
if (auto status = input.define_action({1, "confirm"}); status != input_status::ok)
{
    return status;
}
const std::array bindings{
    atlas::input::binding{1, {atlas::input::device_kind::keyboard,
        static_cast<std::uint32_t>(atlas::input::key::enter)}},
    atlas::input::binding{1, {atlas::input::device_kind::gamepad, 1}}};
const auto context = input.define_context({1, "menu", 10, true,
    atlas::input::activation_policy::require_neutral, bindings});
if (context != input_status::ok)
{
    return context;
}
// The mapper borrows the listener for this call only.
return input.dispatch(frame, monotonic_seconds, ready_events, listener);
```

Include `atlas/input/input_system.hpp` and `atlas/input/key.hpp`, and link
`atlas::input`. Gamepad control codes in this example are synthetic backend
identifiers; a physical gamepad backend is not implemented.

Contexts run by descending priority, then ascending ID. Consuming bindings claim
matching controls against lower contexts; nonconsuming bindings permit sharing.
Within a context, several bindings may contribute to one action. For a given
action, its highest enabled mapped context owns its bindings even when neutral.
Buttons combine by maximum absolute magnitude and a 0.5 threshold; axes sum in
stable mapping/control order. `axis_modifier` supports directional key composites;
scale, radial deadzone, normalization and a bounded modifier chain are provided.
Custom immutable modifiers and triggers execute on the owner. Their methods must
be nonblocking and `noexcept`. The mapper checks `valid()` before publishing a
definition. An empty modifier result, nonfinite output or `trigger_decision::invalid`
fails the admitted dispatch. A normal `trigger_decision::reject` cancels just that
actuation.

`request_context` coalesces enable demands until the next dispatch and is the only
mutation permitted from a listener callback. Conflicting demands log a warning;
the last demand wins. `rebind` replaces a context between dispatches. Its new
interaction generation applies at the next dispatch. Preemption cancels an active
interaction. By default, a control held before activation must become neutral
before it can actuate the new map. `allow_held` explicitly opts out.

Actions emit started, ongoing, performed, completed and cancelled transitions.
Ordinary buttons perform on actuation; value changes can perform again. Hold and
tap use the caller's monotonic clock, including empty dispatches, without sleeping
or scheduling timer jobs. Ongoing is emitted at most once per action per dispatch.
Normal recognized release completes; reset, preemption, disconnection and failed
recognition cancel. One disconnected device does not cancel an action still held
by another matching device. Tap expiry stays rejected until neutral.

## Ready events and ownership

`pointer_scroll` is a transient pointer event: `value` carries signed horizontal
and vertical wheel notches, positive right/down; `position` carries client pointer
coordinates. It is delivered to raw listeners but never retained as held control
state. The Windows adapter preserves fractional wheel deltas and converts screen
wheel coordinates to client coordinates before queuing the event. The UI adapter
converts those notches to its documented logical scrolling policy.

`event_queue` is an owner-affine fixed 256-packet ingress buffer. Publication and
draining do not wait, allocate event storage, or invoke application callbacks.
Each valid queue has a unique nonzero source ID. A zero source reports identity
exhaustion and disables admission. Check `event_batch::status` after draining.
Foreign access returns `wrong_thread` without consuming the owner's events.
Device IDs must remain stable within that source. A family change requires
disconnection. Overflow replaces the batch
with one source reset and ignores more packets until drain, preventing a lost
release from leaving actions latched. Source zero in a reset explicitly resets
all sources. Source/device selectors let callers isolate mappings.

`input_backend::pump` is the extension contract for collecting ready backend
events. It runs on its owner, without waiting or dispatching UI callbacks. A
future SDK that delivers callbacks on other threads requires a separately bounded
ingress adapter. This owner queue is not a cross-thread producer queue.

The Win32 adapter collects primary-pointer movement, button changes, cancellation,
wheel deltas, focus loss, basic keyboard keys and committed Unicode text.
Pointer-button positions use signed client pixels and the action value remains
zero or one. IME composition, touch, multi-pointer input, chord recognition,
device-user pairing, persisted XML maps, a rebinding editor and physical gamepad
support remain outside this adapter.

The application pumps/drains ready events and explicitly calls `dispatch`, even
for an empty frame. Raw packet callbacks precede that packet's action transitions.
The event span must remain alive and unchanged for the whole dispatch.
Listener delivery is synchronous and owner-affine. Both listener methods are
`noexcept` and return `input_status`. Return `ok` to continue, or a failure such as
`listener_failure` or `callback_capacity` to stop the dispatch. The mapper preserves
the first returned cause in `statistics().status` until reset. There is no input
worker, hidden polling thread or wait for new samples. Arbitrary client callbacks can still do
expensive work; this API does not promise wait-free execution or a latency bound.
Independent work belongs to later joined job phases, outside Lua/UI dispatch.

## UI integration and limits

The UI library consumes semantic action values and raw pointer/key replay packets.
It owns focus, capture, hit testing, lifecycle and hierarchy propagation; these
policies are not part of physical input. Semantic actions route to current focus
with their original action ID/value/phase. The shared game/editor demonstration
maps Enter/Space to confirm and Escape to cancel using the same composition.
The shared application bridge bounds each recording to 4096 UI packets.
Physical-only collection discards the incomplete batch on overflow and reports
`input_status::callback_capacity` before opening the target input frame.
See [UI interaction](ui_input.md) for frame and command publication boundaries.

Capacities bound actions, maps, bindings, devices, retained controls, incoming
events and callback attempts. Check `input_system::status()` at startup. Invalid
limits and insufficient storage also propagate through checked operations.
By default the mapper acquires a checked reservation. Applications that previously
passed a PMR resource should provide an exclusive writable byte span of at least
`input_system::storage_bytes(limits)` bytes. The count includes alignment slack,
preflight scratch and replacement bindings. It is zero for invalid limits. The
reservation must remain alive and stationary through mapper destruction.

The game/editor demo allocates that span in a PMR vector in its composition root,
where normal PMR allocation failures are handled. The mapper never grows the
reservation. It separately acquires a small implementation object using nonthrowing
allocation. A failed rebind preserves the current map. Application listeners,
processor ownership and optional diagnostic output have separate storage costs.
Syntax, device and control capacity checks cover the entire batch before frame
admission. Each raw sample reaches its listener before action processing. The
mapper then stages all semantic phases from one recomputation in action order,
including cancellation, restart and resolution when a mapping changes. It checks
the remaining callback budget before delivering any of those phases. Earlier
samples and raw callbacks remain delivered. If a listener itself fails, callbacks
that already ran may have external effects.
Invalid frame/time or preflight failure permits retry of the same frame. After
admission, listener/processor/budget failure neutralizes state and latches failure;
explicit `reset()` is required. Client side effects are not rolled back and reset
does not invoke observers. Destruction must occur on the owner outside callbacks.

Committed Unicode text uses `text_entry`. Create a fixed field with
`text_entry::bounded<128>()` or use a default 1024-byte field. Check the
`text_status` from `begin(value)` or `begin(value, max_bytes, lines)` before
editing. Invalid UTF-8, forbidden controls or a failed capacity check preserve
the current draft and its selection. Use `clear()` to empty the draft and keep
the current policy.

Optional profiling covers dispatch; failed dispatches and conflicting context
requests log warnings through diagnostics. Profiling follows
`ATLAS_PROFILING=auto|on|off`. No per-sample logging or jobs are added.

## Design references and gamepad direction

The action/map/binding vocabulary follows the separation of intent and devices in
[Unity Input System](https://github.com/Unity-Technologies/InputSystem/blob/develop/Packages/com.unity.inputsystem/Documentation~/using-actions-workflow.md)
and [Unreal Enhanced Input](https://dev.epicgames.com/documentation/en-us/unreal-engine/enhanced-input-in-unreal-engine).
This library implements a bounded foundation, not full feature parity.

[SDL3 gamepad](https://wiki.libsdl.org/SDL3/CategoryGamepad) is the recommended
candidate for a future adapter because it provides standardized controls and
extensible mappings with public source under the
[zlib license](https://github.com/libsdl-org/SDL/blob/main/LICENSE.txt).
Its event pump must run on the main thread. The adapter must coexist with the
existing Win32 window and D3D12 renderer. SDK pinning, virtual-device/hotplug tests
and physical integration are tracked in
[#132](https://github.com/ocarizr/atlas-ui/issues/132); no SDL dependency is installed
by this increment. Optional mapping-file bytes must come through the streamer.
