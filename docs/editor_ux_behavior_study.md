# Editor behavior authoring and Play In Editor UX study

Status: required design extension to the [editor UX study](editor_ux_study.md).
The [editor guide](editor.md#viewmodel-authoring) describes the implemented controls.
No live Atlas session or usability test was run for this design study.

![ViewModel schema editing and whole-widget Lua Event routing reference](images/editor_ux/viewmodels_light.png)

This visual reference illustrates the intended final schema/binding workflow and
widget-level route owner. It does not establish that every pictured property adapter
already exists. The [visual gallery](images/editor_ux/README.md) defines its scope.

## Existing foundation and remaining work

[MVVM](mvvm.md) already defines editable schemas with Fields, Actions, Events and
typed Collections, XML serialization, immutable compiled schemas and independent runtime
instances. UI documents declare named model contexts and property bindings.
[Lua domains](scripting_domains.md#scoped-mvvm-listeners) already support instance-scoped
subscriptions to Fields, Actions and Events and dispatch to named Lua handlers.
These runtime capabilities do not supply the proposed visual authoring workflow.

The current editor uses a split-pane panel and a compact Content Browser dock
view of the same drafts. The Inspector supports the existing scalar binding
adapters for Width, Height, Opacity, Visible, and Caption. Those controls have
display-only input paths, so they create one-way bindings. The resolved-value
control opens typed test-value editing for the current Design Preview.
Incompatible referenced schema edits remain
recoverable drafts pending consumer migration. The References view reports
current-widget connections and catalog dependents. Widget settings show the
declared Event signature and validate saved Lua handler declarations through a
compile-only check. Runtime checks the actual returned function. Dedicated PIE emission and
delivery inspection remains part of the runtime inspection work in #91.

The [Flow preview](editor_flow.md#isolated-runtime-preview) already validates and runs
an isolated snapshot. It reads saved UI assets from its retained catalog; unsaved UI
buffers are not overlaid. Its lifecycle is a foundation for PIE, not proof of complete
PIE coverage, authoring-state restoration or draft dependency loading.

## ViewModels workspace and panel

Add ViewModels as a direct Workspace choice. Reuse its document panel as a dockable
tool alongside UI Designer when wiring properties; opening it must preserve the active
widget selection and preview. It may share the bottom dock as a tab with Content Browser
or Animations, without permanently shrinking both panels into three columns.

Use a model/collection outline on the left, an editable declaration table in the center
and a declaration Inspector on the right. The selected asset owns its own dirty state,
history, Save and recovery. Create opens a typed ViewModel asset at an explicit destination;
Open selects an existing definition. Definitions are reusable assets; UI documents attach
them through named contexts, which identify the source instance used by each binding.

The declaration panel provides these views:

| View | Authoring controls |
| --- | --- |
| Fields | Add, rename, remove, type, default value and validation. |
| Actions | Named input protocols with ordered typed parameters. |
| Events | Named output notifications with ordered typed parameters. |
| Collections | Item fields, types and initial keyed records. |
| References | UI bindings and widget event routes using the declaration. |

Supported scalar types are boolean, integer, number and text. Do not offer computed,
nested or nullable Fields without implementing their contracts. Distinguish declarations
and defaults from runtime values. Actions declare callable protocols; defining an Action
does not supply a Lua implementation. Events are emitted notifications, not UI click events.

Renaming/removing a referenced declaration or changing its type shows affected bindings
before applying an explicit migration. Current references use context/member names;
do not claim stable member IDs already make renames automatic. Update owned references
together or retain an explicit unresolved draft. Never silently substitute another Field.
Validation covers duplicate names, exact parameter types and definition limits.

## Property binding in the Inspector

Each bindable element property has an adjacent Bind control. Its picker selects a named
model context, then a compatible Field, then the binding direction. Model context selection
also offers Attach ViewModel or Open definition, preserving the element being edited.
Show the full source, such as `menu_state.can_continue`, next to the bound property.
Dots in member names are literal names; the picker must not invent nested object traversal.

```text
Selected element: continue_button
Visible      [bound]  menu_state.can_continue
Source type: boolean       Direction: ViewModel -> UI
Authored value: true        Resolved value: false
[Change binding] [Open Field] [Remove binding]
```

Default to one-way, ViewModel to UI. Offer two-way only when the property adapter and
the control's input/write-back path support it. A display-only property must not advertise
an editable reverse route just because the binding descriptor has a two-way enum.
Type compatibility and numeric ranges are checked before committing; conversions must
be explicit and follow runtime rules. Unsupported properties show why binding is unavailable.
Caption uses the text adapter and accepts only text Fields.

Preserve the authored literal when attaching a binding. Display its resolved value
separately and restore the literal on Remove binding. A bound literal is not editable
as though it were the current runtime value. Missing contexts, missing Fields, incompatible
types and unavailable runtime values are distinct states with actionable diagnostics.
Do not represent failed binding as zero, false or an empty successful value.

Binding edits belong to the UI document and are undoable. Editing a schema default belongs
to the ViewModel document. An explicit test-value override belongs only to the preview
session; it never changes the schema default or the UI document. Show both ownership
and value provenance so changing a default cannot accidentally become a runtime tweak.

## ViewModel Events to widget Lua handlers

Provide a Widget settings selection separate from the visual root in the hierarchy.
It represents the entire edited Menu, Submenu, Popup or reusable Widget document.
Root replacement must not change its script ownership or silently remove its routes.
The Inspector for that selection contains the behavior script and Model event routes.
This is a proposed document-level authoring concept; current per-element behavior XML
does not by itself establish root-independent widget ownership or route persistence.

Each event-route row chooses a local model context, its Event and a named custom handler
on the current widget's Lua behavior instance. For example:

```text
Widget: main_menu       Script: main_menu.lua
Context: menu_state     Event: authentication_finished(success: boolean)
Handler: on_authentication_finished(success)
```

Forward the Event's typed arguments to that handler in declared order. The handler is
a Lua function, not automatically a ViewModel Action with the same name. Handler discovery
must use a declared contract or safe validation, not execute arbitrary script code as an
editor browsing operation. Show unresolved handlers in drafts; block PIE when a required
route is missing or invalid, even if generic runtime calls allow absent handlers as no-ops.

The target cannot be an Image, Panel or an instance of a nested widget. A nested widget
owns its own behavior and routes; edit those by explicitly opening its source document.
Do not fan out a parent Event to descendants or match callbacks globally by name.
This restriction applies to this authoring feature, not a removal of existing low-level
per-element scripting capabilities. Reusable widget instances get independent subscriptions;
sharing a ViewModel context, where supported, must be explicit.

Register one subscription per declared route when its owning behavior becomes active.
Retire it on disable, removal, successful reload and PIE teardown. Respect existing
owner-thread and synchronization boundaries; do not recursively flush or call stale
instances. A missing script, mismatched signature or failing handler identifies the model,
Event and widget in diagnostics. Expose emission and delivery observations during PIE.
Visual routes and script-authored subscriptions must not automatically install the same
route twice; make their ownership and registration source visible.

## Play In Editor controls and start targets

Provide Play, Pause/Resume, Step and Stop in shared chrome. The start-target dropdown
offers Current widget and Flow from selected screen or configured entry. Current widget
tests its layout, bindings, Lua, animations and supported input in isolation. Full menu
navigation requires a Flow target with the owning regions, routes and linked screens;
never label an isolated widget test as validated navigation.

Show `Editing`, `Starting`, `Playing`, `Paused`, `Stopping` and `Failed` states. Play
displays the target and runtime identity; the viewport and Inspector carry a clear PIE
indicator. The runtime Inspector may change live Field values and emit typed Events or
invoke Actions for testing, visibly marked temporary. Freeze structural authoring for the
initial version so source edits cannot be confused with runtime inspection.

Pause stops logical simulation time, animation advancement and input/action dispatch;
the host keeps rendering, reporting diagnostics and serving Stop. Completed I/O may wait
in runtime mailboxes until an admitted resume/step boundary. Step advances one logical
frame using a declared fixed delta, including the normal model/Lua/input synchronization
phases; it is not a claim that all asynchronous work completes within that frame.

Click the preview to give it input focus and provide an explicit release-input shortcut.
Keep Stop reachable from editor chrome and an editor-reserved shortcut. Escape remains
available for menu Back and popup dismissal; do not consume it globally as Stop.

The controls follow familiar references: [Unity Game view](https://docs.unity.com/en-us/engine/6000.0/manual/unity-editor/editor-windows-views-reference/game-view)
provides Play, Pause and frame stepping, with temporary Play-mode changes; [Unreal PIE](https://dev.epicgames.com/documentation/unreal-engine/ineditor-testing-play-and-simulate-in-unreal-engine)
runs against a duplicate editor world. Atlas adopts isolated runtime testing of UI,
not their gameplay/world subsystems or optional copying of simulation changes into source.

## Isolation and restoration contract

1. Validate pending field edits before entry; invalid or uncommitted text gets a clear
   resolution rather than silently testing stale values. Capture the resulting authored
   baseline, including all open documents' unsaved revisions, dirty flags, undo/redo,
   selections, active workspace, preview camera/zoom, panel layout and focus owner.
2. Create an immutable dependency snapshot using current valid drafts for participating
   UI, Flow, ViewModel and edited script sources, and pinned catalog revisions elsewhere.
   Do not save to disk as a prerequisite. A preview source provider must distinguish
   in-memory drafts from external asset reads, which continue through the streamer.
   Unresolved or inconsistent dependencies fail startup without changing authoring state.
   External VS Code buffers are not editor-owned drafts: acquire their latest saved
   source revision and show that unsaved external edits are not included. The
   [external code workflow](editor_ux_material_study.md#external-source-changes-and-pie)
   defines refresh and restart behavior for scripts and shaders.
3. Construct fresh runtime models, Lua instances, subscriptions, navigation history,
   animation players and input state. Never reuse authoring or previous PIE mutable state.
   Prepare a separate preview process/session; keep authoring state in the editor owner.
   Use a readiness handshake and publish the interactive view only after successful setup.
4. During PIE, runtime mutations never enter authoring undo, recovery, asset catalog
   publication or Save. Runtime state may change freely within that session. Disk asset
   changes do not hot-reload into its pinned snapshot; restart explicitly to test new data.
5. On Stop, stop admitting input, retire listeners and pending result generations, cancel
   runtime loads/work, deliver shutdown lifecycle where valid, and join workers/processes
   before releasing retained resources. Reject late completions from the stopped session.
6. Restore the captured editor view and focus with the original authored revisions,
   defaults, dirty flags and complete undo/redo histories. Discard temporary model values,
   Lua locals, animation state, navigation history and runtime-created objects. Keep logs
   available as session diagnostics, without dirtying a document. Start the next PIE fresh.

Cancellation during startup, Lua failure, failed loading and preview-process termination
must all preserve or restore the same baseline. A failed test must not require reloading
the saved file and losing pre-PIE unsaved work. Stop is idempotent and remains available
while paused, starting or failed. No implicit Keep Simulation Changes is part of this scope.

Restoration is an isolation contract, not a general undo of arbitrary external effects.
PIE native services use preview-specific state, fixtures or substitutes for persistence
and application services. They cannot mutate authoring assets or production services
and then promise Stop will reverse that work. Scripts receive no authoring-write capability.

## Validation and delivery

Implement visual schema authoring and bindings first, widget-owned event routing next,
then PIE dependency snapshots, lifecycle and runtime inspection. Extend persisted formats
and migration deliberately; do not describe these proposals as already serialized features.
Retain the architecture's streamer and job-system UI-readiness prerequisites.

Before production changes, write failing tests for intended behavior. Cover type filtering,
binding removal, unresolved references, schema migration, exact Event argument order,
widget-only targeting, independent repeated instances, no duplicate delivery and listener
cleanup. PIE tests must cover successful navigation and return, unsaved UI/Flow/model/script
drafts, startup cancellation/failure, pause/step/stop, script errors, stale asynchronous
results and repeated sessions. Assert authoring bytes, revisions, defaults, dirty flags,
undo/redo, selections and focus are unchanged after Stop, and that no forbidden source,
catalog or external-service writes occurred. Use controlled signals and diagnostic timeouts.

Usability tasks: create a model, bind Visible to a boolean, route a typed Event to a widget
Lua handler, run the menu, change a runtime Field, navigate, stop and continue the original
unsaved edit. Repeat using keyboard input and diagnose an intentionally broken binding.
