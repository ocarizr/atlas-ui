# Viewport text

`atlas::ui_text` shapes UTF-8 labels, measures them in device-independent
pixels (DIPs), and produces grayscale coverage for the ordered UI paint pass.
Its public contracts use owned, SDK-free values.
Windows uses DirectWrite and installed system fonts. The SDK-free profile can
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
requested family is replaced by Segoe UI, with that substitution visible in
the result. The layout reports logical dimensions, line count, distinct
native faces, and the count of unresolved glyphs. Use the measured
dimensions as an intrinsic size when composing a UI element. Shape the
painted label with its arranged width to preserve wrapping and paragraph
alignment. Font fallback and coverage depend on the installed font set.

DPI changes mask resolution and pixel alignment without changing logical
wrapping. Coverage uses grayscale glyphs with white RGB and alpha suitable
for the renderer's straight-alpha pipeline. The current backend uses system
font families and monochrome outlines.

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
