# Editor materials, shaders and external code UX study

This design extends the [editor UX study](editor_ux_study.md). Material authoring
uses the existing Inspector. The [editor guide](editor.md#asset-workspace) covers
the delivered shader source workflow. No live usability test was run for this extension.

![Material Inspector, UI-quad preview and Content Browser creation choices](images/editor_ux/material_inspector_dark.png)

The reference shows an edited shared material with inputs and the Add menu open.
New materials still begin without user-assigned inputs. The [visual gallery](images/editor_ux/README.md)
distinguishes proposed shader metadata from the existing fixed ABI.

## Current foundation and capability gaps

`ui_content::material_template` already contains a custom Shader reference, a Texture
reference and typed defaults. A `material_instance` references one template and supplies
sparse parameter overrides. Both serialize as XML; referenced shaders are typed assets
whose HLSL source reaches the graphics coordinator through the streamer.

These types use the fixed UI material ABI, not arbitrary user-defined shader parameters
or texture slots. [Renderer content](renderer_content.md#shader-construction-and-cache-policy)
already loads trusted HLSL source and caches successful pipeline descriptions. This
does not implement shader creation, parameter discovery, material Inspector editing,
VS Code launching or live recompilation. The current asset browser exposes explicit
Refresh rather than a background source watcher.

## Content Browser Add menu

The primary Add (+) button opens a labeled menu instead of immediately importing:

| Choice | Result |
| --- | --- |
| Import external asset... | Choose existing texture, audio, video or another supported source. |
| Create material... | Choose a shader, name and destination; create a material asset. |
| Create shader... | Create a named `.hlsl` source from a working UI shader template. |

The destination is the current browser folder, visible in the menu or creation dialog.
Filters never change it. Require a valid collision-free name; cancel leaves no source
or partially registered asset. Allocate persistent identity and publish source/catalog
changes consistently. Retain the existing study's requirement to resolve type-root
storage restrictions before promising creation in arbitrary mixed folders.

Keep Import available as an explicit menu action and optional labeled shortcut. Never
make the plus icon ambiguously alternate between creation and a native file picker.
External sources and internally created material/shader assets share browser navigation,
identity, search, move and reference inspection, while preserving their distinct types.

## Create material and inspect its inputs

Create material first asks the author to select a compatible shader from a searchable
typed picker. It then creates and selects the material in the browser and Inspector.
Do not silently choose a shader or open VS Code instead of creating the material.
The new material records the chosen shader but has no user-assigned inputs: no inferred
textures and no copied values from the currently selected UI element or another material.

Selecting a Material asset changes the shared Inspector to an asset-editing context.
Its header shows the material name, type and dirty state, followed by Shader, the shader's
exposed inputs, validation and an embedded preview. Numeric/vector/color inputs have
typed controls; texture inputs accept compatible asset references through a picker or
drag/drop. Empty inputs are visibly Unassigned. Shader-defined defaults may supply an
effective value, but must be labeled Default rather than serialized as user assignments.

Keep authored assignments, default values and preview-only fallback values distinct.
An unassigned required input produces a diagnostic and an incomplete material state;
it must not crash, silently bind an unrelated texture or appear as a successful render.
An incomplete authoring draft remains editable/saveable, while runtime publication
requires validated inputs. Current strict material parsing may require a separate
draft representation or format extension; do not relax runtime validation accidentally.

The preview uses a UI quad with transparency/checkerboard and controls relevant to the
material, rather than assuming a 3D sphere. Show loading, compiling, incomplete and failed
states. Preview time for animated shader inputs is temporary, never serialized into the
material. Show the selected material in context on a UI element when requested.

Material edits have an asset-owned history and save target. Selecting an element and
assigning a material changes that UI document's reference; editing the shared Material
asset affects its consumers. Make this distinction visible so editing a shared material
cannot be mistaken for a local element override. Preserve any existing template/instance
distinction and identify which asset owns an override.

Changing Shader retains compatible assignments only under an explicit compatibility
mapping. Show removed or incompatible inputs before applying the change; do not silently
drop textures or reinterpret a scalar as a different parameter. Reset input removes the
explicit assignment and reveals its default/unassigned state. Undo restores the previous
shader and assignments together.

## Exposed shader inputs

The Inspector needs a shader input description: stable parameter identity, type,
display label, optional default/range, required/optional state and texture compatibility.
Parameter discovery must combine a validated renderer binding contract with authoring
metadata; arbitrary HLSL variable names alone do not establish editable inputs.
Reflection alone also does not supply meaningful labels, ranges or defaults.

Keep HLSL as the shader source. Shader dependencies and texture references remain
catalog IDs. The first Inspector implementation can derive its metadata from the
current UI ABI without a companion file.

| Binding | Stable Inspector identity | Values and defaults |
| --- | --- | --- |
| Procedural shape, 64-byte `b1` | The 13 authored shape slots in the renderer's lane table | Scalar values with the existing ranges and defaults in `ui::material_style`. Reserved lanes are omitted. |
| Sampled texture, 16-byte `b1` | UV offset and scale slots in the renderer's lane table | Scalars grouped into two vectors in the Inspector. The default offset is zero and scale is one. |
| Sampled texture, `t0` and `s0` | One required Texture input, with the ABI's sampler | A compatible Texture asset ID. The input starts unassigned. |
| Draw tint, both families | The existing material red, green, blue and alpha slots | Linear RGBA with the existing white default, supplied through the draw's vertex color. |

Compile using the Atlas pixel wrapper and admit the shader if its reflected bindings
match a supported family. The renderer maps eligible floating-point fields by byte
offset to existing property IDs. HLSL field and component names can appear in diagnostics
and help text. Inspector labels, ranges and defaults come from the stable slots. An
explicit value equal to its default remains an assignment until the author resets it.

On shader replacement, list the assignments that can be carried forward, the assignments
that will be removed and any newly required input. The same slot in the same family keeps
its value when it passes that slot's validator. Tint slots carry across families because
both use the same draw input. Texture assignments carry between sampled shaders. The
author confirms the replacement as one undoable edit. If the replacement fails compilation,
the old shader and all assignments remain available.

Persist an incomplete template as an authoring draft under a distinct versioned XML root.
The editor can reopen that asset by its catalog ID and present the missing input. The
strict runtime material loader and cook path require a complete template. Completed
templates use the existing runtime XML contract, including optional attributes for
explicit slot values.

## Create shader and open source in VS Code

Create shader writes a `.hlsl` asset using a minimal, immediately compilable template
for the supported UI pipeline. It must compile against Atlas entry points, constant
layout and resource bindings, not merely be valid generic HLSL. Prefer a template that
can demonstrate output without requiring an external texture. Additional supported
template choices may expose texture or shape variants explicitly.

Select the created shader in the browser. Double-click or keyboard Open launches its
actual source file in Visual Studio Code. The Shader Inspector can show source identity,
supported inputs, compile status and Open source; it does not embed a shader graph editor.
Do not open a generated copy whose edits cannot update the catalog source.
Open it within the [project's generated VS Code workspace](editor_ux_workspace_study.md),
shared with Lua scripts, tooling settings and debug profiles, rather than an isolated
file window that loses the project configuration.

Resolve the persisted asset ID to its authorized writable source at launch time so moves
and renames keep working. Launch VS Code with a structured argument list, never shell
text assembled from an asset name. If VS Code cannot be located, show an actionable
Configure VS Code / Retry error without silently changing the target editor or installing
software. Compiler diagnostics should offer Open at line when source positions are known.

The official [VS Code CLI](https://code.visualstudio.com/docs/configure/command-line)
supports opening files and jumping to a line/column. The material-editing precedent is
the [Unity Material Inspector](https://docs.unity.com/en-us/engine/6000.0/manual/materials-and-shaders/materials/class-material),
whose available properties depend on the selected shader. These references inform UX;
they do not establish Atlas shader ABI compatibility.

## Open the current widget's Lua script

While editing a Menu, Submenu, Popup or reusable Widget document, expose Open widget
script with a code icon and label in the ribbon. Resolve its script from widget-level
behavior settings, as defined by the [behavior study](editor_ux_behavior_study.md).
An Image, Panel or nested widget selection must not redirect this command.

The button opens the current document's Lua source in VS Code. Opening a nested widget
as its own document intentionally changes the target. Show the target script in the
tooltip or nearby settings. If the widget has no script, expose Create widget script...
with a clear resulting asset name and destination; create a valid Lua handler-table
template and attach it consistently to the owning widget. Cancel must leave both the
document and catalog unchanged. Missing/read-only sources produce a clear diagnostic.
Launching VS Code does not itself save the UI document, run Lua or activate PIE.

## External-source changes and PIE

Saving in VS Code changes an external source, not an in-memory editor buffer. Detect
changes through an explicit Refresh source action initially; automatic watching can be
added later using the same revision checks. Show when the active preview is out of date.
Refresh acquires bytes through the streamer, validates source, advances the accepted
catalog revision and rebuilds dependent authoring previews deliberately.

Compile a replacement candidate before publishing it. On failure show source diagnostics
and preserve any last valid preview, visibly marked as stale. A newly created shader has
no last valid candidate until its template compiles. Never discard authored material
inputs because compilation failed. Compilation and GPU retirement obey their existing
coordinator ownership and fence rules; avoid repeating compilation for an unchanged source.

PIE captures the latest saved and validated Lua/HLSL sources along with editor-owned
drafts. Unsaved VS Code buffers are unavailable unless a future explicit integration
provides them; do not claim they are captured. A running PIE keeps its pinned source
revisions and offers Restart to use refreshed files. Stop restores editor-owned state;
it does not undo source edits intentionally saved in VS Code during PIE. Report those
source changes as pending refresh rather than overwriting the files to fake restoration.

## Delivery and verification

Implement the Add menu, material creation/Inspector and source-opening integration as
distinct capabilities. Specify shader input metadata and draft validation before general
custom-input editing. Retain streamer and job-system prerequisites; native process/file
integration stays in platform-private implementations. New dependencies, targets or test
labels require component registration and validation of affected consumers.

Write failing tests before production behavior changes. Cover add-menu routing, destination
and collision handling, cancellation without source/catalog leftovers, required shader
selection, initially unassigned inputs, type validation, shared-asset versus local editing,
shader-change migration, compile-failure preservation and correct VS Code arguments.
Validate template compilation and actual material preview pixels on the supported Windows
backend. Test missing VS Code, moved sources, paths with spaces, widget-level script
targeting, repeated refresh, pending PIE source changes and rejection of stale results.
Use a substitute process launcher for unit tests rather than opening an editor per case.

Usability tasks: create a shader, extend it in VS Code, create a material with it, assign
texture/scalar inputs in the Inspector, apply the material to a widget element, open that
widget's Lua script from the ribbon and test the result in PIE. Diagnose one intentional
shader compile error and confirm the preview's last-valid/stale state is understandable.
