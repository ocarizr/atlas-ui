# Editor UX study

Status: implementation design baseline, not an implemented editor contract.
The [design index and issue map](editor_ux.md) connect all studies to implementation
owners and identify decisions and usability validation still required.

This study combines the requested authoring workflow, a source/documentation audit,
and official product references. It is a desk study, not a usability test. The Atlas
application was not launched for this study. Reference screenshots illustrate product
structure; they do not establish usability or identical behavior across releases.

## Selected visual direction

The editor uses shallow chipped-stone panel edges, restrained ochre active controls
and smooth readable fields. These references show the intended complete UI Designer
layout in both themes; the project preview keeps its own independent palette.

![Light chipped-stone UI Designer reference](images/editor_ux/ui_designer_light.png)

![Dark chipped-stone UI Designer reference](images/editor_ux/ui_designer_dark.png)

See the [visual gallery](images/editor_ux/README.md) for image scope and related issues.
Static image details do not override the behavioral and compatibility rules below.

[ViewModels, bindings and Play In Editor](editor_ux_behavior_study.md) extends this
proposal with behavior authoring, widget-owned Lua event handlers and reversible
runtime testing. These are required parts of the proposed editor experience.

[Materials, shaders and external code editing](editor_ux_material_study.md) specifies
the Content Browser add menu, material Inspector and VS Code entry points.

[Project VS Code workspace and debugging](editor_ux_workspace_study.md) defines
automatic project scaffolding, shared Lua/HLSL editing and development debug profiles.

## Findings in the current editor

| Evidence | Current experience | Design consequence |
| --- | --- | --- |
| `assets/editor_tools/shell.xml` | Fixed-position command buttons and three main regions. | Introduce a shared ribbon and resizable workspace regions. |
| `apps/editor/document_session.cpp` | New documents start as a vertical stack; Add child creates a painted leaf. | Let authors choose an explicit root and a typed element to insert. |
| `apps/editor/panels.cpp` | Hierarchy rows display IDs and use pagination; width uses step buttons. | Display name and type in a tree; edit numeric values directly. |
| [Editor](editor.md#asset-workspace) | Browser cycles types, pages seven rows and imports into type roots. | Add folder navigation, simultaneous filters and an explicit import destination. |
| [Flow](editor_flow.md) | Separate graph, history, recovery, bindings and applied preview. | Preserve ownership while making graph editing familiar. |
| [Accessibility](accessibility.md) | Element semantics already have a dedicated staged inspector. | Expand from isolated fields into an inspection and testing workspace. |
| [Localization](localization.md) | Tables, plurals, fallback and locale-aware text exist in libraries. | A translation workspace needs authoring UI; library support is not that UI. |

The generic child is a typed layout leaf internally, but lacks an author-facing
component classification. The current leaf guard already prevents children on leaves.
Vertical placement comes from the default parent, not a horizontal child type.
These findings narrow the reported problem without invalidating the usability issue.

## Reference patterns

| Reference | Observed pattern | Proposed Atlas adaptation |
| --- | --- | --- |
| [Microsoft 365 ribbon](https://support.microsoft.com/en-us/office/foundations-experiences/show-or-hide-the-ribbon-in-office) | Tabs expose grouped commands; the command area can collapse. | Use labeled graphical commands and a collapsible ribbon. |
| [UMG Widget Editor](https://dev.epicgames.com/documentation/en-us/unreal-engine/widget-blueprints-in-umg-for-unreal-engine) | Palette, hierarchy, designer, details and animation tracks. | Adopt the spatial organization and direct manipulation. |
| [Unity UI Builder](https://docs.unity.com/en-us/engine/6000.6/manual/uitoolkits/uielements/uibuilder/uib-interface-overview) | Library, typed hierarchy, viewport and selection inspector. | Separate built-in elements from reusable project widgets. |
| [Unreal filters](https://dev.epicgames.com/documentation/en-us/unreal-engine/filters-and-collections-in-unreal-engine) | Multiple type filters selected from a search-adjacent dropdown. | Use checkbox filters with visible active state. |
| [Unreal search](https://dev.epicgames.com/documentation/en-us/unreal-engine/advanced-search-syntax-in-unreal-engine) | Metadata keys and operators refine asset searches. | Define a small Atlas grammar; do not imply syntax compatibility. |
| [Unity String Tables](https://docs.unity3d.com/Packages/com.unity.localization@1.5/manual/StringTables.html) | Shared keys identify localized string entries. | Use a translation matrix and a focused entry editor. |
| [Accessibility Insights](https://accessibilityinsights.io/docs/windows/overview/) | Semantic inspection, automated checks and assisted keyboard checks. | Combine semantic tree, preview overlays and actionable findings. |

The requested Microsoft pattern is a ribbon. File remains a tab in Office;
the useful distinction is task-oriented graphical commands instead of classic
dropdown menu bars. Atlas should adopt the interaction pattern rather than copy
an entire Office command inventory.

## Shared application shell

Use four stable layers: project/document identity, ribbon tabs and command groups,
document tabs, and the active workspace. Mark unsaved documents in their tabs.
Give each command one visible home per workspace. Keep Save, Undo and Redo in
the shared command strip, with the current history owner named in each command.
The graph toolbar carries graph operations. The Content Browser labels its
separate catalog history explicitly.

Keep Play, Pause, Step and Stop accessible in shared chrome, with a visible PIE
state and start target. PIE is a session state, not another authoring workspace.
While a widget document is active, expose Open widget script in the contextual
Source group. It targets the document-owned Lua behavior independently of visual
element selection.

The Workspace tab owns the workspace picker. The shared identity area displays
the active workspace. Mode switching must never require cycling through unknown
destinations. Workspace selection changes the working surface. Document tabs
choose the active owner.

Each mode remembers its panel arrangement and selection. Switching preserves
unsaved drafts, graph pan/zoom, asset folder/search and the selected animation.
Global Save and Undo must identify their target; changing focus to the asset browser
must not silently redirect a document undo into catalog history.

Use icons with labels, tooltips and keyboard access. Allow ribbon collapse and
restore-default-layout. Start with resizable dock regions and collapse controls;
free docking and detachable windows are a later capability, not a prerequisite.

### Ribbon tabs and command groups

Use the following command placement for the next ribbon concepts. Group labels
identify the task. Button labels below are proposed captions for the design.

| Tab | Group | Buttons and behavior |
| --- | --- | --- |
| **Project** | Project files | **New Project**, **Open Project**, and **Save Project** manage the consumer project. New Project previews the destination before creating the folder. Project-wide settings belong on this tab. |
| **File** | Widget documents | **New Document**, **Open Document**, **Reopen**, **Close**. New Document starts a widget document and Open Document selects an existing XML source. Reopen and Close name the open document they affect and preserve its recovery contract. |
| **File** | Recovery | **Recover Draft** opens the recovery choice for the active document when a checkpoint is available. |
| **Project** | Delivery | **Validate Project** checks the project and its dependency closure. **Export**, **Cook Content**, and **Package** use their explicit target and output when supported by the project tools. |
| **Project** | Development | **Open in VS Code** opens the generated project workspace. |
| **Edit** | Clipboard | **Cut**, **Copy**, **Paste** use the selection and the active surface's accepted types. Paste indicates its destination before committing. |
| **Edit** | Selection | **Select All**, **Clear Selection**, **Duplicate**, **Delete** act on the active authoring selection. Include only commands assigned to Edit for that surface. |
| **Edit** | Elements | **Add Element**, **Wrap in Container**, **Move Before**, **Move After** appear in UI Designer. Add opens the typed library and identifies the destination. |
| **Edit** | Alignment | **Align** offers **Left**, **Horizontal Center**, **Right**, **Top**, **Vertical Center**, and **Bottom** where the selected elements share a compatible coordinate space. |
| **Edit** | Source | **Open Widget Script** appears for an explicit widget owner and opens that widget's Lua source. The Inspector shows the source next to its owning widget and event routes. |
| **Workspace** | Switch Workspace | **UI Designer**, **Flow**, **ViewModels**, **Localization**, **Accessibility** are direct choices in a stable order. |
| **Workspace** | Graph validation | In Flow, **Validate Graph** checks the active graph draft. |
| **Workspace** | Schema validation | In ViewModels, **Validate Schema** checks the active declarations and references. |
| **Workspace** | Translation validation | In Localization, **Validate Translations** checks the active collection. |
| **Workspace** | Inspection | In Accessibility, **Run Checks** inspects the active document. **Start Walkthrough** changes to **End Walkthrough** while active. |
| **View** | Panels | Show or hide the panels supplied by the active workspace. Checkmarks indicate the current visibility. |
| **View** | Layout | **Restore Default Layout**, **Load Layout**, and **Save Layout As** manage arrangements for the active workspace. Dock splitter handles and keyboard adjustments resize the current arrangement. |
| **View** | Viewport | UI previews offer **Resolution**, **DPI**, **Fit**, **Zoom**, and **Preview Locale** when supported. Flow offers graph **Fit** and **Zoom** for the canvas. Canvas and preview headers can show the current values. |
| **View** | Overlays | Offer workspace display toggles such as **Layout Bounds** in UI Designer and **Semantic Names**, **Roles**, and **Focus Path** in Accessibility. |

In UI Designer, the Workspace tab needs only its destination group until a
separate contextual task warrants space.
Hide groups that a workspace does not supply. An available command that cannot
act on the current selection can stay in place with a reason in its tooltip.
On narrow windows, keep group names and place folded commands in that group's
overflow. Keyboard shortcuts and context menus can reach the same command and owner.
Ribbon collapse stays on the tab strip.

The Content Browser's **Add** menu owns external import and material or shader
creation at a chosen folder. Its history stays with the catalog. Flow node and
route operations stay in the graph toolbar and graph context menu. Graph **Apply
Preview** builds the running Flow snapshot from the graph draft and saved catalog
content. Shared PIE controls run an isolated session against the selected PIE start
target. Use distinct labels for these preview operations.

### Workspace layout presets

In the **View** tab's Layout group, **Save Layout As** names the current
arrangement and asks before replacing a preset with the same name in that
workspace. **Load Layout** opens an in-editor dropdown listing all named
layouts saved for the active workspace. Choosing a layout applies it directly.
Show an empty state when the workspace has no saved layouts. **Restore Default
Layout** applies the built-in arrangement and preserves the named presets.

A preset stores panel visibility, dock proportions, and the active tab in each
tabbed dock. Applying it leaves documents, drafts, selection, and preview state
in their existing owners. Keep the current arrangement and named presets in
per-user workspace preferences. Adapt the displayed arrangement to the current
window size and DPI while retaining the saved proportions.

The #224 follow-up delivers named layouts and restart selection independently.
The current shell uses split panes. Active tab persistence applies when an
arrangement includes tabbed docks.

## UI Designer layout

```text
Project / current workspace / Save / Undo / Redo
Project | Edit | Workspace | View
Grouped ribbon commands
Open document tabs
+------------------+--------------------------------+---------------------+
| Element library  |                                | Inspector           |
| Built-in/Widgets |          Design preview        | Element identity    |
| Search          |                                | Parent slot         |
+------------------+                                | Layout / Transform  |
| Hierarchy        |                                | Appearance / Input  |
| Name + type      |                                | Accessibility       |
+------------------+--------------------------------+---------------------+
| Content Browser                 | Animations: list + timeline           |
+---------------------------------+---------------------------------------+
Status / selection path / diagnostics
```

The bottom region spans the workspace width and starts with a 50/50 split between
Content Browser and Animations. The left upper region starts evenly split between
library and hierarchy. These are adjustable defaults, not rigid proportions.
Keep the preview dominant; allow either bottom panel to collapse or maximize.
Smaller windows may tab the bottom panels without losing their state.

### Element library and hierarchy

Group the library into Layout, Visual, Input and Project Widgets. Only expose
supported components. Dragging from the library or using Add inserts a chosen type;
there is no unclassified Add child operation. A widget reference represents an
instance of a reusable source, not an editable copy of its internal hierarchy.

Insertion rules:

- Exactly one root; any supported element can be the root.
- A leaf root, including Image, is a valid one-element UI.
- Canvas, Overlay, stacks and Grid accept children according to their contracts.
- Single-content containers accept one child; generated containers have distinct rules.
- Reject drops onto leaves, self/descendant cycles and invalid container slots.
- Show the candidate parent, insertion position and rejection reason before release.
- An empty document asks for a root; a root preset may default to Canvas explicitly.
- Wrap with container preserves the subtree and is one undoable transaction.
- Provide keyboard Add, Move into, Move before/after and Wrap alternatives to dragging.

Rows show an icon, authored name and type, such as `logo [Image]`,
`actions [Horizontal layout]` or `header [Widget: navigation_header]`.
Selection is synchronized with the preview and Inspector. Support expand/collapse,
rename, search, duplicate and reorder without paging through tree fragments.
Distinguish editor-only locking/hiding from runtime visibility properties.

For Overlay, earlier siblings appear behind later siblings. Dragging a row changes
paint order among siblings; moving inside a stack also changes its layout order.
Do not imply a global Z coordinate or that nodes in different parents share an order.

Compatibility issue: [painting](ui_paint.md#appearance-and-stacking) currently has
explicit sibling `layer` values, with smaller values in front. Equal values preserve
insertion order, independently of stack layout order. Hierarchy-only ordering is a
proposed authoring policy. Preserve old rendering until an explicit migration can
normalize layers and reconcile layout/paint order; never silently erase old values.

### Contextual Inspector

Keep sections stable: Identity, Parent slot, Layout, Visual transform, Appearance,
Interaction, Accessibility and Events. Show applicable fields and explain derived
read-only results. A property imposed by the parent is not an editable local value.
Bindable properties expose a source selector for a named ViewModel context and Field,
with type validation, direction and resolved-value status. Widget-level settings own
ViewModel event-to-Lua routes; selecting a visual child never changes that route owner.

| Selection context | Editable controls | Derived or absent controls |
| --- | --- | --- |
| Root | Root layout, sizing policy and visual transform. | No parent slot or parent-relative anchors. |
| Canvas child | Anchors, pivot, offsets, sizing and alignment. | Show resolved rectangle and coordinate space. |
| Stack child | Order, alignment, margin, grow/shrink and supported size constraints. | Position follows the parent layout. |
| Auto-sized Grid cell | Row/column, spans, alignment, fill, margin and desired size. | Position follows track calculation. |
| Fixed Grid cell | Row/column, spans, alignment, fill and margin. | Cell dimensions are derived; expose sizing only if supported. |
| Overlay child | Alignment, margin, supported size policy and sibling order. | No global layer coordinate. |
| Image | Material, texture, tint, fit/UV and compatible appearance fields. | No child-insertion controls. |
| SDF visual | Supported shape and mathematical parameters. | Not available until the corresponding feature exists. |
| Widget instance | Source reference and explicitly exposed instance properties. | Internal children remain owned by their source. |

Use text-editable numeric fields with units, clipboard, caret/selection and clear
validation. Enter commits and Escape cancels. Invalid values preserve the last valid
preview. A completed gesture or field edit creates one undo transaction. Multi-select
shows common fields and an explicit mixed-value state, never an invented zero.

Separate layout position from post-layout visual translation, scale, rotation and
transform origin. A Grid child lacks a freely positioned Canvas slot, but can still
have a visual transform origin. Do not remove that capability by conflating pivots.

Canvas geometry can later offer `Position + Size` and `Bounds` presentations in the
Inspector. Bounds means left/top/right/bottom for the same axis-aligned rectangle.
Four independently movable corner points mean a deformable quad; that is a different
rendering, hit-testing and serialization feature. Do not promise equivalence or add
it as a simple enum. If retained for exploration, scope it explicitly to Canvas.

### Content Browser

Show the assets-root folder tree, breadcrumb, search, Filters dropdown, Add (+) and
asset grid/list. Add opens a menu: Import external asset, Create material or Create
shader. It never opens a file picker before the author chooses Import external asset.
Materials are edited and previewed in the shared Inspector; shaders open in VS Code.
Start with everything visible. Checkbox types combine with OR;
folder, type and name constraints combine with AND. Search stays within the current
folder subtree unless the author explicitly selects the entire assets root.

Proposed Atlas query examples:

| Query | Meaning |
| --- | --- |
| `button` | Case-insensitive partial name match. |
| `type:texture name:button` | Textures whose names contain button. |
| `name-glob:button_texture*glow` | Names starting with button_texture and ending in glow. |
| `name-regex:^button_texture.*glow$` | The same structural pattern using explicit regex. |

`*` is a glob wildcard; regex uses `.*`. Never infer regex from punctuation in an
ordinary name. Quoted values allow spaces. Dropdown and typed type constraints edit
the same canonical type selection, with visible removable chips. Malformed queries
show an inline diagnostic and are not presented as a valid empty result. Bound regex
execution or use a bounded engine so a query cannot freeze the editor.

Import targets the currently displayed folder and shows the resolved destination
before accepting files. Filters do not select the import destination. Report name
collisions and unsupported files without overwriting existing content. Show progress,
cancel and per-file failure. Moving assets preserves persistent IDs and references.

The current catalog organizes storage by type and restricts moves to a type root.
Mixed folders and cross-folder moves require a deliberate storage/catalog change or
a logical-folder abstraction. A source-explorer view must distinguish registered
assets, unregistered files and unsupported files rather than silently hiding them.

### Animations

Place all widget animation authoring and clip preview controls in **Animations**,
in the bottom dock next to **Content Browser**. The panel header names the owning
widget. Keep the clip list on the left and the selected clip's timeline on the
right, as shown in the [UI Designer concept](images/editor_ux/ui_designer_light.png).

- The clip list owns **New Clip**, **Rename Clip**, **Duplicate Clip**, and
  **Delete Clip**.
- The timeline owns track and keyframe creation and editing, target and property
  selection, curves and interpolation, and event or sound keys where supported.
  Open clip, track, and keyframe detail editors inside this panel.
- The timeline owns clip playback, the playhead, scrubbing, **Record**, and
  explicit event or sound audition when supported. Show the sampled pose in the
  Design Preview. Scrubbing preserves authored base values.

Show only animations declared in the active widget. Opening a nested widget
changes the document owner explicitly. Keep clip selection and playhead state
when the author collapses the panel or switches workspaces. Validate that an
author can create a clip, add a track and a keyframe, edit interpolation, and
preview the result using the bottom panel. [Timeline delivery #102](https://github.com/ocarizr/atlas-ui/issues/102).

## Flow workspace

Use a graph-centered surface with a small region/node outline on the left, Inspector
on the right and collapsible validation/preview observations below. Omit the Content
Browser. Add node is available from the graph toolbar and graph context menu.
A node needs a stable ID/key, readable label, kind and the relevant screen association.

Screen association uses a searchable typed field in the Inspector, not asset browsing
across the workspace. Existing runtime destinations still reference Menu, Submenu,
Popup or compatible legacy UI content. Reusable Widgets are not destinations.

Dragging an outgoing connector to another node creates a transition. The target label
supplies its initial caption; reconnecting updates the caption without changing the
route's stable ID. Existing bindings depend on route identity, not the displayed name.
Multiple transitions to one target can have different guards or operations, so provide
optional semantic labels to distinguish them. Do not require manual output naming
before connecting, or collapse distinct transitions merely because targets match.

Select a node to edit its properties; select an edge to edit conditions, enabled state
and navigation/history operation. Show nested regions explicitly. History Back is a
different operation from a forward edge. Keep source editing, Apply, running snapshot,
Restart and Stop distinct. Applying a draft must not silently save unrelated UI assets.

This is a navigation graph, not a proposal to replace Atlas Flow with a gameplay
state-machine runtime. [Existing Flow contracts](editor_flow.md) remain authoritative.

## Localization workspace

Use collections/languages on the left, a key-by-language matrix in the center and a
focused entry/context editor on the right. Freeze the key and source-language columns;
choose visible target languages. Support keyboard cell navigation, multiline editing,
search and missing-translation filters. Show raw text separately from resolved fallback.

The entry editor shows plurals, source text, referenced UI elements and a preview in
the selected language. Distinguish missing translation, intentionally empty text and
fallback text. Fallback language owns the complete key schema; translation cells must
not silently introduce unknown keys. Preserve Unicode and locale direction, including
RTL. Show whether text fits in context rather than relying only on a string length.

Translation review status, comments, CSV interchange and pseudo-localization are useful
later proposals, not existing runtime features. Import requires an explicit key mapping
and conflict preview. Do not inherit Unity Smart String formatting without an Atlas
formatting contract. A spreadsheet layout alone is insufficient for plural forms.

## Accessibility workspace

Use a semantic tree on the left, the UI preview with optional name/role/focus overlays
in the center and a semantic Inspector on the right. Findings occupy a bottom region;
selecting a finding selects its element and describes a concrete correction.

Keep basic accessibility properties in the ordinary UI Inspector too. This dedicated
mode helps authors inspect the whole experience: accessible name/description and their
localization keys, role, decorative status, focusability, states and supported actions.
Do not confuse the semantic tree with the authored visual hierarchy.

Offer a keyboard/gamepad navigation walkthrough and visible focus path, plus checks
for missing names, unresolved localization, invalid descriptors and supported navigation
failures. Contrast checks and assistive-technology integration need separate capability
validation. Simulations and automated checks do not certify accessibility or replace
manual screen-reader testing. A clean diagnostics list must state its check scope.

## Delivery and usability validation

1. Validate this workspace structure with a clickable prototype and representative tasks.
2. Establish editable text/numeric controls, focus behavior and resizable panels.
3. Implement typed insertion, hierarchy operations and contextual parent-slot inspection.
4. Add folder browsing, coherent filters/search and destination-aware import.
5. Add ViewModel authoring, property binding and widget-level event-to-Lua routing.
6. Rework Flow and deliver PIE with isolated drafts, runtime and restoration on Stop.
7. Add Localization and Accessibility workspaces; scope animation authoring separately.

Before production UI, retain the streamer foundation and job-system UI-readiness gate
required by the architecture. The design is not an exemption from those prerequisites.
Keep authoring drafts separate from preview, platform SDK types private and libraries
independent of editor composition. New production behavior follows test-first development;
new targets/dependencies/labels require component registration and affected-consumer checks.

Run the same representative tasks in the current editor and prototype: create a menu
with an Overlay root; add and reorder images; attempt an invalid Image child; wrap a
subtree; edit Canvas versus Grid placement; import into a nested folder; find an asset
by type/pattern; edit an owner-local animation; connect guarded Flow routes; correct a
missing translation; diagnose and repair keyboard navigation. Repeat without dragging.
During ribbon walkthroughs, ask authors to find document save, widget source,
graph validation, dock sizing and clip playback after switching workspaces.
Record which tab or panel they look in first and which owner they expect to affect.

Record completion, wrong-parent drops, corrections, command discovery, time and recovery
from mistakes. Start with 4-6 representative authors for a formative round; report the
sample and observed outcomes rather than claiming statistical proof. Check 1366x768 and
1920x1080, high DPI, long labels, RTL preview, unsaved mode switches, empty states, invalid
input and import failure. No usability measurements have been collected for this study.
