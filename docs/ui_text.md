# Viewport text

`atlas::ui_text` shapes UTF-8 labels, measures them in device-independent
pixels (DIPs), and produces grayscale coverage for the ordered UI paint pass.
Its public contracts use owned, SDK-free values.
Windows uses DirectWrite with installed and streamed project fonts. The SDK-free profile can
pack and prepare paint from existing masks and reports native shaping as
unavailable.

## Layout and fonts

Call `shape` with a font family, size, width, locale, DPI and paragraph
direction. It returns `shaped_text`. Inspect `error_if()` before borrowing
the complete layout through `value_if()`. Failure carries a portable
`text_errc`, a static operation name and a native status when available.
COM callbacks preserve the first rejected operation and discard incomplete
output. DirectWrite shapes combining marks and mixed-direction runs,
selects system fallback faces and wraps at the logical width. An unavailable
requested family falls back to the configured secondary family and then
to Segoe UI, with the substitution visible in
the result. The layout reports logical dimensions, line count, distinct
native faces, and the count of unresolved glyphs. Use the measured
dimensions as an intrinsic size when composing a UI element. Shape the
painted label with its arranged width to preserve wrapping and paragraph
alignment. Font fallback and coverage depend on the installed font set.

DPI changes mask resolution and pixel alignment without changing logical
wrapping. Coverage uses grayscale glyphs with white RGB and alpha suitable
for the renderer's straight-alpha pipeline. The current backend uses monochrome outlines.

## Plain text boxes

Use one `text-box` child on a leaf. A field owns its text and cannot
also have a caption, a text binding or child elements.

```xml
<ui version="1">
  <element id="notes" panel="leaf" width="320" height="96">
    <text-box value="First line&#10;Second line" placeholder="Add notes"
              multiline="true" wrap="true" alignment="start"
              family="Segoe UI" fallback="Arial" size="16" weight="400"
              italic="false" underline="false" strike="false"
              red="1" green="1" blue="1" alpha="1"/>
    <accessibility name="Notes"/>
  </element>
</ui>
```

Every omitted attribute retains its `ui::text_box_options` default. The
default value and hint are empty. A field starts enabled, editable,
single-line and unwrapped. The default style uses Segoe UI at 16 DIPs,
weight 400, upright, undecorated, opaque white and leading alignment.
Explicit attributes override individual defaults. Alignment accepts
`start`, `center` and `end`. Size is 1–256 DIPs, weight is 1–999 and
RGBA channels are in [0, 1]. Wrapping requires multiline mode.

An optional `font` attribute holds the persistent ID of a catalog asset of
type `font`. The prepared dependency closure includes its revision. The
streamer supplies binary data during composition, subject to the 16 MiB
file limit and the aggregate Flow startup budget. DirectWrite tries the
first family in the file before installed families. An unusable font
falls back to the authored family, secondary family and Segoe UI in that
order. Missing required catalog dependencies reject prepared construction.
Prepared UI v19 appends field defaults for the view and each widget.
Documents without text boxes retain their existing wire version.

Each placement owns a bounded 4096-byte UTF-8 draft and 64 undo steps.
Click or focus the field to type. Left, Right, Home and End move by scalar
or to a document boundary. Shift extends selection. Ctrl+A/C/X/V select
all, copy, cut and paste. Ctrl+Z and Ctrl+Y undo and redo. Enter commits
a single line. In multiline mode Enter inserts LF and Ctrl+Enter commits.
Leaving focus commits a changed value. Escape restores the previous commit.
Windows owns IME candidates and delivers confirmed text via WM_CHAR.
Hosts with their own preedit UI can use `text_box::compose` and `insert`.
The hint never enters the selection, clipboard or accessible value.
`read-only="true"` permits selection and copy. `disabled="true"` also
removes input eligibility.

Use `input_session::find_text_box` on the owner to inspect the current
draft. Register `observe_text` between frames to receive the handle,
borrowed UTF-8 value and a commit flag. A false flag signals an edit.
Edits leave the serialized defaults unchanged. `shape_text_box` supplies
glyphs, selection rectangles and caret geometry for shared presentation.
The Windows accessibility provider exposes Edit, focus, enabled state,
read-only policy and the current value through the snapshot.

## Rich text boxes

A leaf can use one `rich-text-box` in place of `text-box`. Both support
the same attributes, input commands, accessibility value and edit limits.
The example styles the four bytes of the emoji and adds a gap before the
second paragraph.

```xml
<ui version="1">
  <element id="message" panel="leaf" width="320" height="120">
    <rich-text-box value="A🙂B&#10;Next" multiline="true" wrap="true" size="18">
      <run start="1" length="4" family="Segoe UI Emoji" fallback="Segoe UI"
           size="28" weight="600" italic="false" underline="true"
           red="1" green="0.7" blue="0.3" alpha="1"/>
      <paragraph alignment="center" spacing="8"/>
      <paragraph alignment="start"/>
    </rich-text-box>
  </element>
</ui>
```

- `start` and `length` count UTF-8 bytes after CRLF and CR normalize to LF.
  Runs must be ordered, nonempty, disjoint, inside the draft and aligned
  to Unicode scalar boundaries. Gaps use the field style. Run attributes
  inherit the field's inline defaults, including strikeout. Runs request
  installed families. An unavailable family uses its fallback and then
  Segoe UI without changing the authored name. The optional project font
  supplies the field default.
- Omit the paragraph table to inherit field alignment and zero spacing.
  Otherwise supply one record per paragraph, including empty paragraphs
  and the one after a trailing LF. Spacing adds 0–4096 DIPs before the
  next paragraph. A split copies the original paragraph style. A join
  keeps the leading paragraph's style.
- XML, prepared UI and input registration reject invalid data before
  publication. Prepared UI v20 stores the optional formatting for each
  field in the view and reusable widgets. Plain fields alone still use v19 when no preset is bound.

During an open frame, call `input_session::format_text` with a complete
inline style or `format_paragraph` with alignment and spacing. Standalone
fields expose `text_box::format` and `format_paragraph`. Formatting a
selection replaces the selected styles in one undo step. With no selection,
an inline style applies to subsequent typing until navigation. Otherwise
typing inherits the preceding scalar at a boundary, or the first scalar
at the start of the field or selection. Paragraph formatting includes
the caret paragraph or all paragraphs touched by the selected bytes.
Read-only fields and active preedit reject formatting. Inspect `formatting()`
and `committed_formatting()` alongside the draft and committed strings.
Style-only changes participate in notifications, commit, Escape and history.
Preedit uses transient ranges and caret geometry.

Windows copies Unicode text together with a private `Atlas.UI.RichText.v1`
companion. The versioned UTF-8 record includes the same text, default
appearance, rebased runs and selected paragraphs. Pasting into a rich field
applies the copied paragraphs to the affected lines. Missing, malformed,
oversized (over 4 MiB) or mismatched companions fall back to plain text.
Plain fields always use the Unicode representation. Invalid text leaves
the existing selection and history intact.

## Project text style presets

Register a UTF-8 XML asset (up to 16 KiB) with catalog type `text_style`.
The name is a nonblank display label. Renaming the label or moving the
file preserves the catalog ID used by every consumer.

```xml
<text-style version="1" name="Heading" family="Arial" fallback="Segoe UI"
            size="28" weight="700" italic="true" underline="false"
            strike="false" red="1" green="0.8" blue="0.2" alpha="1"
            alignment="center"/>
```

Use the same ID on plain and rich fields. Declare the typed dependency in
the project catalog so the bundle includes the original style XML.

```xml
<rich-text-box preset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"
               value="Hello" italic="false">
  <run start="0" length="1" weight="400"/>
</rich-text-box>
```

Resolution starts with the ordinary field defaults, then applies the
preset, explicit field attributes and finally explicit run attributes.
Each color channel inherits independently. Here the first letter stays
at weight 400 and all letters stay upright even if the preset changes.
Alignment inherits through the field to each paragraph. Paragraph spacing
remains local. The optional project `font` belongs to the element and
takes priority over the installed families. A missing or invalid preset
uses ordinary defaults under the local attributes. During XML composition
a missing project font uses installed families. Both emit a `ui.text`
warning with the asset ID. Native font substitution is reported by
`text_layout::family_substituted`.

Use `create_text_style` with a configured style, then save the result with
`write_text_style_xml`. Read it with `parse_text_style_xml`. Bind its typed
ID with `apply_text_style`, passing the `text_style_binding` bits to keep
local field properties. When first binding a literal rich field, differences
from the field become run and paragraph overrides. For an explicit equal
value, set its presence bit in the corresponding mask. Keep masks in the
same order as their ranges. Use `resolve_text_style` for a preview and
`detach_text_style` to freeze that appearance without the reference.

Use `update_text_style` and save a new revision under the same ID.
Recompose consumers to see the new defaults. Existing input sessions keep
their snapshots. Prepared UI v21 preserves the typed reference and override
masks in the view and widgets. Rebuild prepared views after a revision
change. Missing or stale dependencies still fail prepared mount validation.

## Painting and lifetime

Pack one or more shaped labels with `glyph_atlas::pack`. Check its result
before sharing the immutable atlas. `label(index)` and `glyph_quads` both
report out-of-range labels through `text_errc::label_index`. Identical masks
share a region across labels. Immutable RGBA8 pages have transparent gutters
around every mask. The pack is bounded by page dimensions, page count,
a 64 MiB pixel budget, and 65,536 positioned glyphs. An oversized mask or
exhausted pack fails before a candidate is returned.

On the graphics coordinator, call `uploaded_atlas::create` with a reserved
positive texture-key range. Creation, `ready()` and `bindings()` return
renderer resource results. Polling returns a successful false value when
uploads are still pending. Requesting bindings during that time reports
`resource_errc::uninitialized`. A host can continue using the old atlas
until the replacement is ready. `glyph_quads` translates and clips a label's packed
placements. Insert them into the desired painter order and call
`ui_renderer::paint_renderer::submit_quads` with the viewport and all
referenced texture bindings. At matching viewport scale, one atlas pixel
maps to one output pixel.

The renderer protects page textures and views through the last submitted
GPU fence. Atlas destruction invalidates handles immediately and leaves
physical reclamation to the resource store. If admission exhausts the
resource or descriptor budget partway through an upload, the candidate
releases all handles it acquired. The previous atlas can stay active.

Retain layouts and pages while text, font, width and DPI remain valid.
Shaping and packing are synchronous CPU operations.
The editor retains its last usable chrome when caption preparation fails.
On first publication it can still display controls without labels. Standard
container allocations and shared ownership remain subject to the process
memory budget. A typed failure covers rejected input, explicit admission
limits and native operation failures.
Hosts can prepare independent labels as jobs and publish immutable results
on their existing phase boundary. The graphics coordinator owns upload,
submission and retirement.

## Localized labels

`localized_label::create` resolves a compact key and subscribes only after
the first layout succeeds. A failed count or language refresh keeps the
previous layout. Snapshot queries from another thread return no layout.
It retains owned glyph/text snapshots across language and count changes and applies
new natural dimensions through normal owner-side layout invalidation. See the
[localization contract](localization.md) for fallback, RTL, plural and teardown behavior.
