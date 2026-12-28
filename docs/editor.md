# Atlas Editor

[Editor UX design reference](editor_ux.md) links the required workspace/interaction
design to its implementation issues and outstanding validation. The studies describe
intended behavior; the behavior below describes the current implementation.

Run `atlas_editor --document path/to/view.xml` to open an authored viewport UI
document. A missing file starts a generic document, and Save creates it at that
path. The default path is `atlas-ui.xml` in the launch directory. Use `--warp`
to select software graphics.

## File and Project ribbons

Use **File** to create, open, reopen, close, or recover a widget document. The shared Save command writes the active document. Select **Project** to manage the consumer project.

- **New Project** opens a form inside the editor, using the active workspace theme. Enter a **Project name**, choose a **Location**, review the resulting **Project folder**, and select **Create Project**.
  Git for Windows must be on PATH. The editor prepares a local Git repository with a descriptor,
  catalog, typed content folders, add-ons, Lua tests, README, ignore rules, a VS Code workspace,
  and a staged engine submodule pin. Creation works offline. An existing folder is preserved.
- **Open Project** selects an existing `atlas.project.yaml`. Both New and Open launch a separate
  editor window so the current window retains its drafts.
- **Save Project** writes dirty UI documents across the project's open tabs and an edited flow.
  Catalog edits already persist as they are applied. If a write fails, correct the error and retry.
  The document strip's Save command still saves the selected owner.
- **Project Settings** opens a modal for build profiles, output folders, the executable icon, and
  bundle encryption. It reloads saved settings each time it opens.
- **Build Tools** on the Project Ribbon contains **Cook Project**, the **Incremental Cook** toggle,
  and **Package Project**. [Cook and package a Windows game](projects.md#package-a-windows-game)

Run `git submodule update --init` in a generated project when you want the pinned engine sources.
The project descriptor and VS Code workspace use relative paths. See [External projects](projects.md).

## Workspace shell

Run `atlas_editor --workspace-shell --document first.xml --document second.xml`
to exercise the [shared application shell design](editor_ux_study.md#shared-application-shell).
Interactive launches use the ribbon by default. Use `--classic-shell` for the previous editor layout or `--workspace-shell` to enable the ribbon during a graphics smoke test.

- **Workspace** directly selects UI Designer, Flow, ViewModels, Localization, or
  Accessibility. A Flow source uses the same `--flow` option and independent
  graph history. Switching workspaces keeps open UI documents and their unsaved
  revisions. The document strip marks dirty sources with `*` and supports direct
  activation. The current document is named in the shared Save, Undo and Redo
  controls. Catalog history is labeled in the Content Browser.
- The workspace shell remembers the last UI document for each workspace that
  uses the document strip. UI Designer and Accessibility also restore their
  selected element by its authored ID. The bookmark resolves only against
  documents opened at launch. A missing document or element leaves the
  launch selection in place. Flow opens the supplied graph with its initial
  graph selection.
- **Workspace** keeps the same destination list across modes. **View**
  appears when the current prototype workspace offers dock controls.
  The prototype's **Edit** tab carries widget source commands in
  UI Designer. In Flow, the shared command strip owns graph Save, Undo and
  Redo, and the graph toolbar contains graph-specific actions.
- Designer places the Element Library above the typed hierarchy, with the design
  preview in the middle, the contextual Inspector at right, and the Content
  Browser and Animations side by side below. With `--asset-root`, the browser
  exposes typed rows, text search and catalog history. The Accessibility
  workspace opens the existing staged text and numeric semantics inspector.
- In **View**, use **Panels** to show or hide docks. The **Layout** group has
  **Save Layout As** to name the current arrangement and **Load Layout** to
  pick a saved arrangement for this workspace from a dropdown. Saving over a
  name requires confirmation. **Restore default layout** resets the dock
  arrangement and keeps the saved layouts. Use **Resize docks** for keyboard
  sizing or drag the splitters. The current arrangement, named presets, and
  workspace and ribbon selection are stored in the per-user
  `AtlasUI/workspace.yaml` file. Drafts still use document recovery. Layouts
  adapt to the current window size and DPI. The shell currently uses split
  panes, so there are no dock tabs to track.
- **Tab** and **Shift+Tab** move focus through available commands. **Enter** and
  **Space** activate the focused command. Play, Pause, Step and Stop show their
  PIE dependency (#91). Source editing and project workspace launching are
  tracked by #210 and #105. The animation timeline (#102) and translation
  editing (#213) have their own deliveries.

### ViewModel authoring

Open **ViewModels** to create or open a project definition. The source list keeps
independent drafts. Use the declaration table to select a Field, Action, Event,
or Collection, then edit its details in the Inspector. Actions and Events have
ordered typed parameters. Collections have item Fields and initial keyed records.
The workspace shows the current widget's references and a fitted design preview
alongside the schema when the window has room. In UI Designer, **Attach ViewModel**
opens the same drafts in the bottom dock and keeps the current widget selected.
Use **Checkpoint** and **Recover draft** to store or restore a draft associated
with the source revision. **Save ViewModel** publishes a catalog revision.

Enter a **Context** name and choose **Attach to current widget** to use a saved
definition. In the UI Designer, choose **Bind** by Width, Height, Opacity,
Visible, or Caption. Caption accepts a text Field and shows the resolved text in
Design Preview. Select a context and a compatible Field. These display
properties use one-way bindings. The picker exposes the source and the resolved value.
**Remove binding** restores the authored value. Binding changes use the widget's
history, and schema edits use the ViewModel's history. A referenced definition
can save compatible Field defaults and additions. Incompatible changes remain
in the schema draft for an explicit migration of its consumers.

Select the resolved value in the binding picker to open **Preview only**.
Use **Edit test value** to try a value of the Field's type, or **Reset to schema
default** to clear it. Test values affect every binding to that Field in the
current Design Preview. They leave the widget, ViewModel, and undo histories
untouched. Rebuilding the preview for an authored change starts from schema
defaults.

Choose **Widget settings** in the hierarchy to select a catalog Lua script for
the current document. A route identifies a local context, an Event and a Lua
handler. The editor lists the ordered Event arguments and validates the route's
source against the schema. Declare each handler exposed for routing with a
`---@atlas-handler on_changed` comment in the saved Lua file's leading comments.
The editor compiles the source without running it, checks the declared names,
and flags unresolved routes. The runtime checks the actual function in the
returned table. Open a nested widget's source to edit its routes.
See [widget behavior persistence](ui_authoring.md#widget-behavior) for the source
and prepared content formats.

### Typed UI authoring

Select a container and choose a built-in type from the Element Library, or drag
the type to a container row. Hierarchy rows display the authored name or stable ID
with the element's type. Use the row toggles to collapse subtrees and **Search
hierarchy** to find names and types. Clicking a painted element in Design Preview
selects its authored row and Inspector values.

Drag an existing row onto a container or use the before and after targets at its
right edge. For keyboard operation, choose **Move selection**, then activate a
destination row or its before/after target. During a drag the status strip shows
the candidate position and any structural rejection before release. **Identity** provides name editing,
duplication and wrapping. Every accepted operation creates one undo revision.
Generated containers own their children. Leaves reject children, and a single leaf
is a valid root. The current authoring limit is 256 elements.

**Parent slot** shows Canvas, Grid, stack and common slot fields where applicable.
**Layout** edits requested dimensions in logical units and labels resolved viewport
bounds when space permits. **Visual transform** owns translation, scale, rotation
and transform origin. **Multi-select** shows shared fields and marks differing values
as **Mixed**. Use Left, Right, Home, and End to move the caret, and hold Shift to
extend the selection. Ctrl+A selects the draft, and Ctrl+C, Ctrl+X, and Ctrl+V use
the Windows clipboard. Enter applies the draft in one revision. Escape cancels.
An invalid edit or paste keeps the last valid authored values and preview.

Existing sibling layers stay effective. For an Overlay, **Migrate Overlay layers**
sorts its direct children into the current paint order before resetting their layers.
Greater legacy values come first, and equal values retain their prior relative order.
The resulting hierarchy reads back to front. Undo restores the original values and
order. Stacks may use independent order keys, and moves before or after a stack child
use its order key. Other containers retain explicit layers.

The optional XML element `name` is an editor label. The element ID continues to
identify references, and cooked runtime UI does not require the label. In
**Project widgets**, choose or drag a catalog widget to place an independent
instance. Clicking painted widget content selects its placement. Open the
source from **Identity** to edit the widget's internal elements. Widget assets
with an item contract are used by collection generation. Widget definitions
currently cannot contain other widget instances.

Use `atlas_editor --workspace-shell --graphics-smoke-test` for a bounded
WARP presentation check of the prototype. The editor test suite also exercises
direct navigation, draft preservation, owner-specific Flow save, keyboard focus
and activation, disabled commands, preference write failures, layout reset, and
logical-to-physical coordinate changes. These scenarios feed the #206 walkthrough.
A native WARP walkthrough at the default 960×540 client size checked the ribbon,
document owner labels, Inspector controls, and the split Content Browser and Animations
dock in dark and light themes. Hiding the Inspector in **View** expanded the preview.
**Restore default layout** restored the Inspector. Formative user validation remains open.

### Animation timeline

In **UI Designer**, use **+ Clip** in the **Animations** dock. **Clip** opens the
name, duration, duplicate, delete, reverse and bounce controls. To start a
clip from runtime input, enter a declared ViewModel Action as `model.action`.

Select an element in the Hierarchy or Design Preview, then choose **Tracks +**.
The picker labels layout, visual, material and reflected shader channels.
Choose a channel to create its first key. Drag the ruler to scrub in one-percent
increments. Select a track to record the current value at the playhead or edit
a key's value, time and outgoing curve. Scroll over the track list to reach
additional targets, or use **Maximize** to expand the dock. **Event +** creates
an event at the playhead. The event editor selects a named cue, a widget script
handler or a host audio cue.

The dock shows only clips declared by the active document. The captured pose
uses the runtime animation player and **Stop** restores its base. Selection and
playhead are retained across Designer workspace and document switches.
Saving, undoing and redoing use the widget's ordinary document history.
The optional **Event monitor** displays crossed markers during playback.
Scrubbing and design playback leave application services inactive.

## Graphics smoke validation

`atlas_editor --graphics-smoke-test` exercises hidden WARP rendering until three
frames have actually reached presentation. It allows up to thirty seconds before
the first presentation for cold device, shader and text initialization, including
instrumented builds. Each newly observed presentation then starts a ten-second
stall deadline. Polling without additional presentations never extends that deadline;
the third presentation completes the exercise even if main-thread observation is delayed.
Normal interactive execution does not use this smoke watchdog.

CTest gives the whole smoke process ninety seconds, including setup and joined
render teardown. The internal timeout still propagates through the normal cleanup
path. These are diagnostic liveness budgets, not rendering performance targets.
Clock-controlled tests cover initialization, progress, exact timeout boundaries
and delayed completion without sleeps.

## Flow graph tool

**Flow** opens the Atlas graph workspace; **UI view** returns to element authoring.
`--flow path/to/flow.xml` selects its independent source, defaulting to
`atlas-flow.xml` beside the startup UI document. Graph and UI save/undo/recovery
state remain separate.

- **Screen +** creates a stable-ID node in the selected region. **Choose typed
  asset** cycles compatible catalog references. Unassigned nodes remain saveable.
  Captions, region and initial focus are editable in the inspector.
- Drag nodes to move them. Hold **M** while selecting for multi-selection. Select
  source then destination and press **Connect**. Background drag, or **Space** plus
  drag, pans. **Zoom + / -** zooms around the view center. View changes do not dirty
  the document; a completed multi-node drag creates one undo revision.
- **Region +** creates an owned region when a screen is selected. Its inspector
  defines owner, Submenu Area element, entry screen and remembered tabs. Region
  buttons choose the destination region for new nodes.
- Route rows open the transition inspector: endpoints, history operation,
  enabled state and nested outgoing AND/NOT predicate groups with typed arguments.
- Select a UI element in **UI view**, then its Flow context in the graph. The event
  inspector enables interaction/focus and binds supported events to permitted
  navigation or registered actions. Tab bindings declare their submenu region.
  Existing bindings can be edited/removed. These changes dirty the UI document;
  **Save Flow** saves only the graph.
- Field editing accepts letters/digits, **Backspace** (or **Left**) to erase,
  **Space** for underscore, **Enter** to apply and **Esc** to cancel. It is a bounded
  ASCII editor, not an IME/text editor. Inspector pagination retains access to long
  condition and argument lists.
  **Up/Down** steps a numeric field by one, or by 0.1 when it contains a decimal.
- **Save Flow** accepts complete or incomplete drafts. **Recover** explicitly
  restores a checkpoint; **Discard** removes it. Autosave/window close checkpoints
  both document types. `--recover-flow` restores a checkpoint at startup even when
  the graph source is malformed.

Optional `--flow-actions <script-asset-id>` discovers a project callable entrypoint
and its declared script dependency closure through typed streaming. Imports use
canonical catalog asset IDs. Discovery registers bounded sources in an isolated
`project` registry and does not invoke registered actions or predicates. Native
contributors use the same [descriptor contract](scripting_callables.md).

The graph tool authors [documents and bindings](editor_flow.md). **Apply preview**
validates an independent graph snapshot and its streamed screen compositions before
installing the shared Flow runtime. The isolated Flow view supports nested Submenu
Areas, Tab Group routes, popup policies and real Atlas input. It is separate from
the ordinary single-document authoring preview. Save UI content and refresh changed
catalog assets before applying; unsaved UI buffers are not overlaid onto the catalog.

**Apply** uses the current graph draft and latest explicitly discovered callable
sources. **Restart** reconstructs the last applied snapshot. **Cancel load** drops
pending application/navigation; **Stop** retires the preview without changing
source or recovery files. **Graph** returns to editing. Changes never apply
implicitly. Invalid bindings, condition schemas or streamed sources preserve the
last valid preview and report a diagnostic.
**Resume preview** returns from the graph to that running snapshot without applying
the current draft. Each explicit apply acquires a fresh catalog mount, while the
running preview retains its prior mount independently.

The Flow sidebar shows presented screen/region identities, focus ownership,
history, the requested route and bounded condition results. **Next route** and
**Traverse route** send diagnostic requests through actual runtime guards; they
are not input replay and cannot prove arbitrary Lua reachability. Popup Back uses
Escape; portable hosts can supply their own performed semantic Back action.

The hierarchy lists authored element IDs and highlights the selection. The
inspector changes width and visibility, adds a generic painted leaf to a panel,
and removes nonroot subtrees. Undo and Redo restore up to 32 retained revisions.
New creates a generic document in another session. Reopen captures unsaved
edits in recovery and loads the saved file after successful validation.
Save writes canonical [UI XML](ui_authoring.md)
through a flushed sibling temporary file and replaces the destination.

The editor owns the editable document and its history. Each successful edit
constructs a separate runtime instance before publishing the new preview. The
main owner builds and routes the Atlas UI panels and submits immutable paint
packets. The render coordinator uploads [glyph pages](ui_text.md), presents
the panels and preview together, and retires graphics through GPU fences.

The bootstrap supports viewport documents of up to 256 elements. Preview
construction retains immutable typed catalog mounts from the asset workspace.
Unavailable asset references retain their authored values and show a failure
placeholder until a valid source mount can be prepared.
File bytes are read through the streamer. The Windows editor persistence
boundary handles authoring writes. The game executable remains a separate
consumer of the runtime libraries.

## Documents and recovery

Repeat `--document` to open several files in one editor window. Each option
that takes a path or asset ID requires a nonempty value before the next flag. Each of up
to 32 documents owns its selection, dirty state, undo/redo history and runtime
preview. The bottom bar shows the current filename. **Next document** cycles
through open sessions. **New** creates an `untitled-N.xml` target beside
the active document and rejects occupied source or recovery filenames.
**Close** checkpoints dirty edits before retiring the current session.
The window retains one document until application shutdown.

**Save Project**, **Cook Project** and **Package Project** check Flow and all
open UI tabs for pending recovery before writing any tab or starting a build.
Resolve each conflict first. In Flow, use **Recover** or **Discard**. In a UI
tab, use **Recover** or explicitly **Save** the current document. A storage
failure after those checks can leave earlier tabs saved. Unsaved tabs stay
dirty and can be retried.

Reloading a dirty UI tab first checkpoints the draft. After the saved source
loads, that checkpoint remains available through autosave and normal close
until you resolve it. A failed reload retains the active document and history.

Autosave checkpoints changed dirty revisions every 30 seconds and before
normal window close. A document `view.xml` has an independent checkpoint
`view.xml.atlas-recovery.xml`. Source and checkpoint writes use the same
flushed sibling-temp replacement. Autosave preserves the document's dirty
state. Repeated intervals skip unchanged revisions. Undoing to the saved
revision retires a checkpoint created by the current session.

**Recover** restores a checkpoint as an undoable dirty revision. Use
`--recover --document view.xml` to start from recovery even when the source
is malformed. With repeated document arguments, this option restores each
selected file from its checkpoint. Save accepts the active content into
the source file and removes its checkpoint. A checkpoint discovered on
ordinary open is protected until Recover or Save resolves it. Closing an
untouched session preserves that existing checkpoint.

A checkpoint error keeps live sessions available and displays a message.
The window retries pending close once per second, allowing storage to be
fixed or a successful Save before shutdown. The workspace's explicit
discard policy removes a checkpoint before retiring an owner. All these
operations run on the editor owner after event callbacks return. Source
reads use the streamer and join their delivery before returning. Persistence
is synchronous in this implementation, so slow storage can pause the editor
during autosave. Immutable render packets retain their own values through
document switches and shutdown.

## Authored editor tools

The editor loads its shared shell and tools from `content/editor_tools` beside
the executable. The repository sources are in `assets/editor_tools`. They are
staged with the editor, so changes in a fork are available by default to every
project using that build. The shell declares the panels and controls in
[UI XML](ui_authoring.md). Its Lua behavior forwards authored action bindings
to native editor commands. Hierarchy rows and selection details come from the
editor's live authoring state.

Project tools go in `editor_tools` next to the document selected by
`--document`. With several documents, the last argument selects the tool
origin for the window's lifetime. Give that directory a [typed catalog](assets.md#xml-catalog-v1)
named `catalog.xml`, with logical root `tools` and exact byte lengths. Every
UI entry is a selectable tool. Register referenced ViewModel XML and Lua files
in the same catalog. The editor mounts the two origins independently and
labels the entries **Editor** and **Project**. The **Tools** button cycles
through their panels and the document preview. Restart the editor after
changing catalog entries or source files.

Start a panel by authoring and saving its geometry as UI XML. Add optional
`text` captions, bindings and behaviors in the XML, then register that file.
The shipped `width.xml`, `commands.xml` and `commands.lua` show a complete
tool. Each opened panel gets its own UI and Lua state. Lua can queue
`add_child`, `remove`, `narrower`, `wider` and `toggle_visible` through
`native.call("editor.command", command)` during input dispatch. The installed
shell also has the document lifecycle commands New, Save, Reopen, Undo and
Redo, and can queue `next_document`, `close_document`, and `recover`.
Each panel can queue up to 32 commands per input phase. The host rejects
unknown commands and lifecycle requests from project tools. A denial or a
33rd command cancels the panel's entire batch. Commands run on the editor
owner after routing and synchronization succeed. A Lua handler failure
during shared dispatch discards pending commands from both authored panels.

Shipped controls bind both pointer release and semantic `activate`, so keyboard and assistive
activation enter the same ViewModel/Lua command path. Tool panels keep explicit authored
navigation mappings; panels without one use the standard keyboard navigation defaults.
The shared shell exposes an `inspector_controls` region for its ordinary inspector controls.
The host hides that region while the dedicated accessibility inspector is open, suppressing
both pixels and semantic/input exposure. A custom shell without that region remains usable
normally; opening the dedicated inspector falls back to the recovery chrome rather than
exposing overlapping controls. See [accessibility](accessibility.md) for staged semantic edits.

Tool panels use solid geometry and authored captions. Each origin can
register up to 16 contributed panels, and each panel can contain up to 256
elements. An invalid catalog is logged independently of the other origin.
An invalid shell leaves the native recovery interface available, and an
invalid contribution is skipped when selected.

## Asset workspace

For a consumer workspace with a project descriptor, run
`atlas_editor --project path/to/atlas.project.yaml`. The descriptor owns the
source roots and catalog. See [External projects](projects.md) for the schema,
authorized roots, and source control setup.

With `--workspace-shell`, the Designer's **Content Browser** shows typed
folders and their source files. Open a folder from the list and use the
breadcrumb to return to an ancestor. Search applies to filenames in the
current subtree. It starts with all types. **Filters** and `type:` terms
edit the same selection, so selecting several types matches any of them.
The browser combines that selection with the current folder and all name
terms. Select a filter chip to remove it.

Enter a partial name such as `button` or combine terms such as
`type:texture name:"main button"`. Use `name-glob:button*glow.png` for
wildcards or `name-regex:^button.*glow[.]png$` for a regular expression.
Search limits input to 512 UTF-8 bytes and uses RE2 for bounded pattern
evaluation. Invalid queries display a diagnostic. Rows distinguish registered
assets, missing registrations, unregistered supported sources and unsupported
files. Reopen the folder to refresh its filesystem listing.

**+** opens the creation menu. **Import external asset** picks one source
after you open a typed folder, shows its destination, and waits for confirmation.
The open folder determines the destination and type independently of the
search filters. Existing destinations are protected. A supported unregistered
file already at that destination can be registered in place. The browser
shows the pending import and allows cancellation before catalog publication.
In the `shader` folder or one of its subfolders, **Create shader** accepts a
portable filename and creates a registered `.hlsl` source at that destination.
The starter renders a procedural gradient on a UI quad using the shape
material bindings. It requires no texture. **Cancel** closes the form before
any source or catalog changes.

In a `material` folder, **Create material** opens the Inspector to enter a
filename and choose a UI shader. The shared asset starts with no explicit
assignments. Its Inspector shows shader inputs, defaults, explicit assignments
and an independent UI-quad preview. A sampled material can be saved as a draft
while its required texture is unassigned. Runtime publication requires the
texture. **Save** writes the shared asset, and **Undo** restores the previous
asset edit. Changing shaders prompts for confirmation before removing
incompatible assignments.

Drop a texture or material on a Visual element in the **Paint** Inspector.
A material reference uses **Edit shared material** to return to the asset
Inspector. In **Animations**, select the element and use **Tracks +** to
key its compatible scalar and color inputs. The timeline and Inspector
use the same material slot identities, and time sampling changes only
that element's instance. A restoring tint clip returns to the element's
current palette color when it ends. A texture assignment is an asset reference.

In an external project, double-click a registered shader or activate **Open source**
in the shader or material Inspector to open the current HLSL source in VS Code
alongside the generated workspace.
**Project > Open in VS Code** opens the workspace by itself. **Edit > Open
widget script** opens the Lua asset attached in Widget settings for the
current document. If there is no script, **Create widget script** creates a
Lua handler table for the displayed widget and ViewModel context after
confirmation. Install VS Code and add it to PATH or set
`ATLAS_VSCODE_EXECUTABLE` to the absolute path to `Code.exe`.
After saving the HLSL source on disk, select **Refresh** to check it against
the fixed shape or sampled UI material ABI before accepting a new revision.
A compile error reports the compiler diagnostic and preserves the accepted
catalog revision. Refresh reads the saved file on disk.

The browser labels each type folder with its logical catalog root. In
standalone mode this corresponds to a directory in the selected asset origin.
With `--project`, the descriptor maps those keys to configured directories.
The file picker and import confirmation use the resolved physical path. The
`script` and `application_script` roots both use the Script filter.

The **Assets** breadcrumb is a navigation root. A move or rename keeps the
asset ID and stays within its source root. The repository retains the previous
source for catalog history. Browsing and authoring reject traversal through
links and junctions inside the asset origin. Mixed-type storage requires an
explicit migration.

### Classic asset panel

The **Assets** button opens the type-oriented Atlas UI browser. Set
`--asset-root path/to/content` to select a writable editor workspace; the
default is `editor_assets` beside the last `--document` path. A fresh workspace
gets its own persistent namespace and `catalog.xml`, with directories named
`ui`, `view_model`, `flow`, `script`, `texture`, `shader`, `material`, `video`,
`audio`, `localization`, `menu`, `submenu`, `popup` and `widget`. Logical
subdirectories refine each type. Installed
editor tools keep their separate namespace and mount; this browser writes only
to the selected content workspace. External project descriptors and add-on
registration remain separate integration work.

Click the type button to cycle categories. Search matches case-insensitive
relative paths, including folders. While the browser is active, letters and
digits extend the search, Left removes a character, and Escape clears it.
**Next** pages through seven rows. Selecting a row displays its persistent ID,
revision, importer settings and dependency/reference counts. Missing files are
marked in the list.

**Import** opens a native file picker. A file already inside the selected type
root is registered in place; an external file is copied into that root using
its filename. Import dependencies first: UI, material and flow XML are parsed
on a ready job to extract typed references, and ViewModel XML is validated.
The full catalog must validate before publication. Explicit menu/submenu/popup/widget
sources also validate their XML presentation kind against the selected category. Other types are registered
as raw sources; registration does not decode images, compile shaders or execute
scripts. Source acquisition and hashing use the streamer and the application's
shared job pool, with one accepted import at a time. The owner rechecks the
acquired file generation before publishing the prepared bytes. **Cancel**
invalidates its publication generation before requesting I/O cancellation.

**Move** selects a new filename inside the same type root, preserving the asset
ID and revision when the bytes and dependencies are unchanged. It also performs
renames. **Relink** selects replacement bytes for that ID.
**Refresh** re-reads an existing source and compares its SHA-256 fingerprint,
byte length and dependencies; an unchanged source does not add a revision.
Changed sources and **Settings +** advance revisions and invalidate transitive
dependents and derived-product links. Settings + advances the raw importer
settings version; this browser does not yet expose type-specific importer forms
or generate derived previews. Source changes are checked explicitly by Refresh,
not by a background filesystem watcher.

**Assign** records a selected texture or material reference on the selected UI
element and participates in document undo. **Open UI** opens a registered UI
source against the current catalog snapshot. Referenced textures remain typed
authoring references; the bootstrap preview does not upload those textures into
GPU residency. **Remove** unregisters an asset only when catalog dependencies
and open document histories do not reference it. **Undo** and **Redo** retain
16 catalog snapshots each, separately from document history. History restoration
also rejects removal of identities referenced by open documents or their undo
and redo stacks.

### Import memory and recovery

The workspace accepts 1,024 records and 4 MiB of catalog XML. Raw sources
must be nonempty. Their size can exceed the import buffer budget. Set
`asset_transfer::limits` per request. The default raw chunk is 1 MiB and
the input budget is 16 MiB. The smaller value bounds a single exact range,
including the final partial range. Zero capacity rejects the transfer.
Typed XML and explicit whole-source validators such as shader refresh require
one contiguous input of at most 16 MiB that must fit the budget. Registering
media never invokes a decoder.

One coordinator per active transfer waits for each streamer ticket. The ready
job checks the range and updates SHA-256. The coordinator writes that same
buffer and releases it before admitting another range. Registration and
refresh skip the copy. The owner polls completed bytes and checks both the
catalog generation and source snapshot before publication. Cancellation or
shutdown stops admission, drains accepted work and discards the private copy.

Source writes preserve old files for move, relink, unregister and undo.
Reopening always reads the last committed catalog. The publication boundaries
for a copied source are as follows.

1. During writes, the exclusive temporary file is marked for deletion on
   close. A failed write or flush leaves the original catalog intact.
2. After flushing, the owner clears deletion and renames the open file
   without replacement. If catalog replacement fails, rollback marks that
   same handle for deletion. Interruption in this interval can leave a
   temporary file or a complete unregistered source. Neither is adopted or
   deleted automatically on reopen.
3. After atomic catalog replacement the complete new file is committed.
   Undo history remains session-local. Concurrent external edits during
   import or undo are unsupported.

Catalog replacement remains synchronous on the owner. Slow storage can
pause publication. The panel reports progress and failures. Diagnostic
scopes cover opening, preparation, inspection and publication.
`asset_repository::progress()` exposes the current or last transfer's
processed bytes, extent, acquisition seconds, peak streamer reservation
and successful payload allocation count. These counters exclude parser
objects, job metadata, filesystem cache and other process memory.

The Windows editor test filter `Ranges/import_size_test.*` records elapsed
time, throughput, allocation count, peak bytes and longest owner call in
GoogleTest XML. Owner calls cover begin and polling through publication.
They do not measure a rendered frame. The tests verify bytes and budget
limits independently of timing.

Local Windows x64 Debug measurements below are medians of three isolated
runs with two workers, including the catalog commit. The previous whole-file
path took 22.3 ms for 1 MiB in a single baseline run and rejected 16 MiB
plus one byte. The new single-range 1 MiB case took 17.0 ms. These samples
guide the default and are not performance guarantees.

| Source | Peak input | Allocations | MiB/s | Longest owner call (ms) |
| --- | ---: | ---: | ---: | ---: |
| 1 MiB | 64 KiB | 16 | 46.3 | 4.14 |
| 1 MiB | 1 MiB | 1 | 58.7 | 3.67 |
| 16 MiB + 1 B | 64 KiB | 257 | 74.9 | 4.96 |
| 16 MiB + 1 B | 1 MiB | 17 | 114.2 | 3.57 |
| 16 MiB + 1 B | 4 MiB | 5 | 115.8 | 3.59 |

Each range incurs one streamer admission, I/O completion and ready job.
The 1 MiB default kept throughput close to 4 MiB with a quarter of the
peak input. The 64 KiB runs illustrate the combined cost of more frequent
reads, writes and scheduling. Use streamer lifetime and inspection profile
events to investigate individual transfers.

See [Flow graph documents](editor_flow.md) for the independent graph-document,
history, runtime-candidate and recovery contracts.

[Semantic palettes and editor themes](ui_palettes.md) describe independent
chrome/preview contexts, user YAML overrides, preset/reset controls and
literal versus semantic tint authoring. **Project palettes...** in the UI-view
inspector creates, edits and saves typed project palette assets. **Use saved
palette in previews** applies the saved selection to open documents and the Flow
preview and records its stable ID in project-owned `editor-preview.yaml`.
Editor extensions require semantic chrome colors from the editor palette;
project previews use their separate context.
