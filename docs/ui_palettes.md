# Semantic palettes and editor themes

`atlas::ui` supplies immutable semantic palettes and explicit owner-thread palette
contexts. `atlas::ui_content` supplies XML, prepared binary and typed streamer
adapters. These libraries do not depend on editor code or a graphics backend.

A palette contains a contract identifier and a complete set of case-sensitive
keys. Identifiers contain ASCII letters, digits, `_`, `-` or `.`, with at most 64
characters. A definition contains 1–256 unique colors. Compatible themes have the
same contract identifier and exactly the same keys, independent of declaration
order. Partial themes, aliases and inheritance are not supported. Missing keys,
duplicate keys, nonfinite channels and incompatible replacements fail validation.

## Authoring and construction

Palette content uses XML:

```xml
<palette version="1" contract="menu.v1">
  <color key="background" value="#17191DFF"/>
  <color key="text" value="#EFE8DCFF"/>
  <color key="accent" value="#BD8A45FF"/>
</palette>
```

Source colors require `#RRGGBBAA`. RGB is sRGB; alpha is linear, straight alpha.
Parsing converts RGB once into linear floats. Native `palette_definition` values
are already linear. `encode_palette`/`decode_palette` preserve exact native floats
under a versioned, extent-checked and checksummed envelope. XML serialization
rounds native colors to the nearest sRGB8 representation; it is not a lossless
storage format for arbitrary native floating-point values. ICC/display color
management is outside this contract.

Use `palette::try_compile` for native/prepared construction, `parse_palette_xml` for
source bytes, or `load_palette` for a typed `asset_type::palette` reference. The
streamer is the only read boundary. Invalid definitions and malformed XML
return a null palette. Use `try_find` and `try_color` for checked lookups.
A failed `palette_context::select` returns false and retains the previous selection. Source and prepared palette payloads are
limited to 64 KiB. Bootstrap loading can wait on the owner; frame-time acquisition
must use staged completed reads, not block CPU workers on I/O. `publish_palette`
checks the captured catalog revision/mount generation before selecting a candidate.
Failed reads, cancellation, invalid definitions and stale publication do not
replace the previously selected palette.

An application owns one `palette_context` per independently styled domain and
passes it through `ui_content::construction::palette`. UI documents retain
semantic sources alongside their literal values:

```xml
<paint fill="true" r="1" g="1" b="1" a="1" color-key="background"/>
```

`color-key` selects the primitive tint. `material-color-key` independently selects
the material tint and requires an inline or referenced material. An empty key
uses the literal value; an unknown key is an error, not a silent fallback. The
host selects the palette asset/context; UI documents do not embed a global theme
or a filesystem path. Prepared UI v11 retains these sources and resolves keys
once when constructing an instance. Earlier prepared versions remain readable;
documents without semantic sources retain their existing encoding.

## Frame ownership and invalidation

Select a compatible immutable snapshot on the context owner, between frame
phases. Call `instance::refresh_palette` before presentation, or let the normal
`synchronize` phase apply it. Capture snapshots on the owner before passing
immutable colors to workers. Mutable context operations from another thread are
rejected.

Instances retain sparse generation-checked bindings to compact palette slots.
An unchanged selected snapshot performs no element traversal. On replacement,
only referenced colors that differ update their paint/material values. Layout
inputs, computed geometry, focus, model state and animation clocks are preserved.
Removed element identities are skipped. No job is scheduled per key or widget;
cheap color publication remains serial.

An explicit semantic source replaces its stored literal base. Paint and material
tints are separate multipliers. Active material animation/state channels retain
their current output; a theme switch updates their underlying base without
overwriting the active sample. Unanimated tint channels update immediately.
The current MVVM scalar binding vocabulary does not expose color channels, so
there is no competing MVVM color writer. Hosts adding native/Lua writers must
respect the declared source and owner phase rather than concurrently mutating
the same values.

Palettes are bounded individually, not a whole-process memory quota. Consumers
can retain older immutable snapshots; those leases count against their own
residency budgets. Palette tables and sparse bindings allocate during compilation
and construction. Timing and allocator evidence must distinguish those costs
from warmed publication and from editor packet copies.

## Editor preferences

The editor exposes a **Theme...** inspector page with light/dark presets, a
semantic swatch selector, a bounded hex draft, Apply, Reset swatch and Reset all
overrides. Preset selection resets overrides. Draft text is private until Apply;
Escape or focus loss cancels editing. Presets are immutable native definitions
compiled by the shared palette technology. This controls colors; the chipped
stone material treatment and broader editor UX redesign are separate work.

The native host reads `%LOCALAPPDATA%/AtlasUI/editor.yaml` through the streamer
and writes through the editor's atomic persistence service. This is user
configuration, outside engine/submodule source and project content:

```yaml
version: 1
preset: dark
overrides:
  accent: '#C19050FF'
```

Unknown/duplicate fields, invalid colors, unsupported presets and unknown keys
are rejected. Startup keeps the default theme if the saved file is invalid.
Edits validate and persist before publishing the new theme; a failed save keeps
the previous selection. No filesystem watcher or implicit configuration hot
reload is installed. SDK-free builds have no native preferences path.

Editor chrome and document preview use separate contexts. Chrome recoloring
retains cached layout, input identities and glyph masks; immutable render packets
are copied to preserve readers. Changing inspector labels or navigating panels
still uses the existing chrome reconstruction path. Literal/semantic paint and
material source controls edit the selected document through one validated undo
transaction. Their choices come from the preview context, not chrome preferences.
The bootstrap host restores a project selection before opening documents;
application hosts may also supply a project palette through the reusable
construction API. Without a selection the editor uses an independent complete
`atlas.project.v1` palette, whose initial values match the dark preset.

## Project palette authoring

**Project palettes...** opens a paginated inspector browser for palette assets in
the active project's typed catalog. Create a palette or open a registered one;
edit its contract, semantic key names and `#RRGGBBAA` values, and add or remove
swatches. Enter confirms a text draft; Escape or focus loss cancels it. Names,
uniqueness, color ranges and size limits use the shared content validators.

**Save palette** writes canonical XML and commits a catalog revision without
changing the running previews. A new palette uses `palette/<name>.xml` under
the project asset root. Later saves retain its asset ID and write a fresh
revision source, preserving old bytes for catalog undo. Existing destinations
are never overwritten. Failed catalog publication rolls back the newly owned
source. Palette source revisions share the catalog's session-local undo/redo
history; the inspector's unsaved draft has no recovery journal.

**Use saved palette in previews** reloads the current saved asset through a fresh
catalog/streamer mount and explicitly selects it for all open UI documents and
the Flow preview. Unsaved drafts cannot be selected. Compatible changes retain
the document trees, layout, focus and animation state. A different contract or
key set requires successful private construction of every open document before
any context changes; missing keys reject the selection. These replacements
preserve authoring/history but restart transient preview state. Stop an active
or loading Flow preview before changing its contract. Compatible color changes
are visible on its next frame without stopping it.

Selection persists in project-owned `editor-preview.yaml` beside the asset
catalog, separate from user chrome preferences:

```yaml
version: 1
palette: '018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001'
```

The stable typed identity resolves the latest committed source revision on
restart. Unknown, duplicate or malformed fields, missing assets and invalid
palettes log a warning and retain the default project palette. A failed
configuration write cannot publish a new live selection. Loading is an explicit
bounded owner operation, not a file watcher; an already running context keeps
its immutable colors until **Use** is requested again. Creating, reading,
saving and selecting palettes have diagnostics scopes. Tiny palette work stays
inline and reuses the application job pool for streamer I/O.

## Editor extension policy

Installed and project-supplied editor tools use `atlas.editor.v1`; their painted
elements require valid semantic `color-key` references, and materials require
`material-color-key`. Literal fallback values may remain serialized but cannot
be the active source. Custom material shaders are rejected for tool chrome;
built-in shape effects, opacity and transforms remain available. Scrollbar
thumbs use the editor's `control` swatch, including after theme changes.

Before applying a tool's complete owner command batch, the host rejects material
RGBA writes from scripting or animation. Other commands in a rejected batch are
not applied, and the normal invalid-tool recovery path reports the error. This
is a chrome ownership rule, not a restriction on project UI: document and Flow
previews retain their independent project context and normal literal/material
capabilities. Tool captions use the shared editor text color. The policy does
not provide arbitrary project preview embedding inside extension documents.

## Validation and measurements

The palette tests include independent contexts, strict XML/YAML, exact prepared
colors, missing keys, incompatible swaps, animation ownership, stale mounts,
cancellation, failed preference writes and cached editor packet recoloring.
The dense publication case uses 513 bound elements and 20 alternating selections.
It records construction time, publication P50/P95, retained tree PMR bytes and
publication PMR allocation count as GoogleTest XML properties. Timing has no
pass/fail threshold; deterministic assertions check geometry and allocation
invariants.

After building the `ui-content` tests, collect the measurements with:

```powershell
build/windows-msvc/tests/ui_content/Debug/atlas_ui_content_tests.exe `
  --gtest_filter=palette_instance_test.DenseThemePublicationDoesNotAllocateTreePmrOrInvalidateLayout `
  --gtest_output=xml:build/palette-probe.xml
```

Use an optimized build and record hardware/profiling policy before setting a
production budget. This probe measures owner color publication, excluding XML
acquisition, layout, paint packet generation, GPU work and editor packet copies.
Its PMR counters do not include all standard-library, palette-table or process
allocations and are not a whole-process memory bound.
