# Graphics pipelines and ordered passes

The renderer exposes `<atlas/renderer/passes.hpp>`. The public API is
platform-neutral; the selected Windows implementation compiles HLSL with DXC and
records Direct3D 12 commands under `libs/platform/windows/renderer/`. Backend
selection still follows `ATLAS_TARGET_PLATFORM` and native integration settings.
SDK-free builds validate data contracts and explicitly report the missing backend.

## Minimal submission

The application owns a device and a `resource_store`. Create one `pass_renderer`
over that store; it shares the device, queue, CPU PMR resource and diagnostics.
All renderer calls and final destruction belong to the device coordinator thread.

```cpp
using namespace atlas::renderer;
const auto storage = resource_store::try_create(graphics);
if (!storage.has_value()) {
    return false;
}
auto& resources = **storage.value_if();
const auto coordinator = pass_renderer::try_create(resources);
if (!coordinator.has_value()) {
    return false;
}
auto& renderer = **coordinator.value_if();
const auto output = resources.try_create_texture({640, 360, texture_role::color_target});
const std::array<vertex, 3> triangle{{
    {{0, 0.7F, 0}, {1, 0, 0, 1}, {}},
    {{0.7F, -0.7F, 0}, {0, 1, 0, 1}, {}},
    {{-0.7F, -0.7F, 0}, {0, 0, 1, 1}, {}}}};
const auto geometry = resources.try_create_buffer({sizeof(triangle)});
const auto pipeline = renderer.try_create_pipeline({});
if (!output.has_value() || !geometry.has_value() || !pipeline.has_value()) {
    return false;
}
const auto uploaded = resources.try_upload(*geometry.value_if(), std::as_bytes(std::span{triangle}));
if (!uploaded.has_value()) {
    return false;
}

draw_packet draw;
draw.pipeline = *pipeline.value_if();
draw.vertices = *geometry.value_if();
draw.vertex_count = 3;
std::array<pass_description, 1> passes{};
auto& pass = passes.front();
pass.color.target = *output.value_if();
pass.draws.push_back(draw);
const auto frame = frame_plan::try_create(passes);
if (!frame.has_value()) {
    return false;
}
const auto completion = renderer.try_submit(*frame.value_if());
if (!completion.has_value()) {
    return false;
}
return surface.try_present(resources, *output.value_if()).has_value();
```

Uploads and passes use the same ordered queue, so submission does not require a
CPU wait between them. Check the submission result before using the fence.
Use `resources.try_wait(*completion.value_if())` for an explicit diagnostic sync point. Normal
applications limit outstanding frames, collect completed work and wait only when
reusing bounded frame slots. Editor and game use this same generic pass path.

## Fixed pipeline and vertex ABI

The initial primitive is a non-indexed triangle list. `vertex` contains a float3
position, float4 color and float2 UV, with a checked 36-byte interleaved layout.
Positions are transformed by the draw's row-major 4x4 matrix; clip-space Z is in
the D3D zero-to-one interval. The vertex color is multiplied by a float4 tint.
The same input can express 2D primitives or transformed 3D geometry.

Pipelines select colored or textured builtins, opaque/straight-alpha/premultiplied
blending, optional depth writes/testing and a linear or nearest clamp sampler.
Rasterization uses solid fill with no face culling and one sample. Depth targets
are D32 float and use less-or-equal comparison.
The alpha equation is source alpha plus destination alpha times one minus source
alpha. Colored, textured and custom programs using premultiplied blending provide
linear RGB already multiplied by alpha in their pixel output. The built-in
coverage program accepts straight tint and multiplies by final alpha for that blend mode.

Custom shaders receive trusted, in-memory UTF-8 HLSL and explicit entry identifiers.
The renderer does not install an include handler or open shader files. Content
resolution and preprocessing belong above the renderer/streamer boundary. The
supported shader resource ABI is at most 80 bytes of `b0` constants (matrix and
tint), one float Texture2D at pixel `t0`, and an ordinary pixel sampler at `s0`,
all in space zero. Custom pipelines may also opt into an optional 64-byte
pixel-only `b1` constant payload. Reflection rejects other bindings, arrays and oversized
constant buffers. Only a shader actually consuming `t0` requires an SRV in its
draw packet. This is a compatibility check, not a sandbox for hostile shaders.
Custom vertex inputs and outputs must match the fixed pipeline ABI. Compilation
or pipeline creation errors publish no handle or GPU work. Device-local shader/pipeline caching and
asset orchestration belong to [renderer content](renderer_content.md).

Viewport material shaders register through `ui_renderer::paint_renderer`.
They use the fixed vertex program and define
`float4 atlas_material(float4 color, float2 uv)`. The adapter generates the
pixel entry and passes the interpolated tint and inherited opacity in `color`,
and the element coordinates in `uv`. Return straight-alpha linear RGBA,
factoring in the incoming alpha. The adapter retains painter order and inherited
scissor.

| Material family | Pixel bindings |
| --- | --- |
| Texture | `b1` contains one float4, with UV offset in XY and scale in ZW. The shader reads a float Texture2D at `t0` and may use the clamp sampler at `s0`. |
| Shape | `b1` contains four float4 values. They carry corner radii in TL/TR/BL/BR order, bevel/scale/morph/outline, glow/reveal/gradient/phase, and union weight with three reserved zeros. UV spans the local quad. |

Reflection checks the exact `b1` byte count and the selected family's texture
policy. UI pipelines share an explicit color attachment format, defaulting to
RGBA8 UNORM. The graphics coordinator registers fresh keys for replacement
sources and fence-retires released pipelines. Use a distinct runtime key for
each shader publication while old snapshots can still exist.

## Texture formats, color and mip chains

| Format | Sampled | Color target | Depth target | Tight texel |
| --- | --- | --- | --- | --- |
| `rgba8_unorm` | Yes | Yes | | 4 bytes, linear RGBA |
| `rgba8_srgb` | Yes | Yes | | 4 bytes, sRGB RGB and linear alpha |
| `r8_unorm` | Yes | | | 1 byte, linear coverage |
| `d32_float` | | | Yes | 4 bytes, float depth |

`texture_format::automatic` preserves the RGBA8 UNORM and D32 defaults.
The pipeline's `color_format` must match its attachment. sRGB views decode RGB
when sampled. sRGB attachments accept linear shader outputs and clear colors,
blend in linear space, then encode RGB for storage. Alpha stays linear. Premultiply
in linear space before storing premultiplied input in an sRGB texture. Upload and
readback transfer stored bytes as-is.

Sampled textures accept a contiguous mip chain up to the full extent.
Each level halves the previous dimensions, rounding down with a minimum of one.
Pass the tightly packed bytes starting with mip zero, with no row padding or
gaps between levels. One upload stages and publishes the entire chain through a
single fence. The SRV exposes all levels. Attachments have one level.
`resource_store::try_readback(texture, mip)` returns the tight stored bytes of one level.
The renderer accepts caller-prepared mips. Content preparation owns downsampling,
alpha-aware filtering and padding around atlas regions. Whole-chain replacement
uses the same ordered upload API.

The `coverage` program samples linear R8 through the same t0/s0 bindings.
The quad's UVs select the atlas region. Coverage multiplies the vertex/tint alpha.
The texture and descriptor remain fence-retained through upload and drawing.
Glyph shaping, atlas packing and material asset authoring belong above this API.

## Attachment and ordering contracts

- A pass has one color target and optional depth target with matching dimensions.
  A depth-enabled pipeline requires that depth attachment; a depth-disabled
  pipeline requires a pass without it. Use a later color-load pass for overlays.
- `clear` initializes the entire attachment; `load` requires initialized stored
  contents. `store` publishes its result; `discard` invalidates those contents
  for future loads, sampling, readiness and readback until reinitialized.
- Texture creation alone does not initialize data. Depth targets are initialized
  by passes, have no SRVs and do not accept raw uploads. Color targets can also
  receive a normal RGBA upload. The explicit state API rejects incompatible roles.
- Draws have optional pixel viewport and scissor rectangles. Defaults cover the
  attachment. Rectangles and vertex ranges are checked before submission; empty
  scissor rectangles deliberately draw no pixels. Matrices and tints must be finite.
- `frame_plan` deep-copies pass values and nested draw vectors. Subsequent caller
  mutation cannot alter the snapshot. Handles describe identities, not ownership:
  releasing a referenced handle before submission makes the snapshot invalid.
- Reuse an existing `frame_plan` for unchanged content; copying it shares immutable
  storage without allocating. Reconstruct it when descriptions change. The span
  returned by `passes()` is borrowed and requires a surviving owner of that snapshot.
- Both `try_submit` overloads pin the snapshot and use the same complete validation
  and borrowed-parameter resolution. Supplying an executor changes recording policy,
  not ownership or validation. There is no separate fast/legacy submission API.
- Validation resolves the entire snapshot and simulates resource states and
  initialization in stable pass order before recording. A later pass can sample
  a stored earlier target without a CPU wait. Sampling the active color attachment
  through any of its SRVs is rejected. An invalid later pass submits no earlier
  work and changes no live resource metadata.

The frame is an ordered sequence, not an optimizing render graph. State changes
are derived from validated use and emitted on the shared direct queue. Attachment
outputs stay in render/depth state until their next use; sampled inputs become
shader-readable. Diagnostic readback restores the scheduled state.

## Ownership, capacity and presentation

Pipeline handles have renderer-local provenance and generation checks. Release
invalidates them immediately; collection reclaims their slots only after the last
GPU fence. Resource/descriptor fences extend automatically for every submitted
draw, attachment and presentation copy. A pass renderer retains the store state
even after its facade is destroyed, and drains before releasing native state.

`pass_limits` bounds pipelines, passes and draws per frame, and outstanding command
batches. Capacity includes retired objects. Admission returns a checked failure without
blocking or submitting a partial frame. Each command allocator/list and its RTV/DSV
heaps are exclusively owned and reused only after completion. Metadata capacity is
reserved before execution, so retention does not allocate after queue submission.
Persistent registries and command pools use the injected PMR resource; immutable
snapshots, validation scratch, strings and DXC/driver memory use their normal
allocators. No global allocation replacement is installed.

`surface.present(resources, output)` copies initialized single-level RGBA data from
the same device into a matching swapchain. The copy restores the source state and
protects its lifetime through the copy fence.
The copy preserves stored bytes, including sRGB-encoded RGB from an sRGB target.
It does not stage through CPU memory. Closed or suspended
surfaces submit no copy. Frame slots retain store ownership until safe reuse;
completed resources can still be collected independently. The extra offscreen
copy is an explicit foundation choice, not a claim of optimal presentation cost.

## Diagnostics and jobs

Pipeline creation, validation, submission, presentation and shutdown expose CPU
scopes through inherited diagnostics and `ATLAS_PROFILING=auto|on|off`. Lifecycle
and failure logging remain independent of capture. There is no per-draw info log. Separate fenced GPU duration counters
cover pass execution; see [timing semantics](render_host.md).

Jobs can prepare exclusively owned CPU geometry and immutable pass descriptions.
Wait for CPU readiness before coordinator submission; do not call the GPU API or
wait for GPU fences from a CPU worker. The integration test samples an asset
prepared with attached jobs and uploaded through the normal resource store.
The default submission stays sequential. [Parallel recording](renderer_recording.md)
uses optional joined command recording through the existing application scheduler.
The Windows backend skips unchanged graphics bindings within each command list;
this preserves painter order and resource transitions. A root signature change
invalidates required root arguments; a list reset invalidates all cached bindings.

WARP tests inspect pixels for color, textures, depth, blending, viewport/scissor,
custom shaders and swapchain copies. Queue gates exercise capacity and retirement
without sleeps. Invalid-input tests check that fences and initialization remain
unchanged. These checks do not establish hardware throughput or device recovery.

[Content preparation](renderer_content.md) and [render-host lifecycle](render_host.md)
are separate consumers. The fixed primitive ABI does not implement indexed/instanced
geometry, MSAA, general material layouts, lighting or UI semantics.

The [frame allocation measurements](renderer_frame_allocations.md) compare immutable
snapshot copies and complete submission before and after removing redundant resolved
description copies. Submission pins one shared snapshot and borrows its immutable
parameters through joined recording, while retaining complete validation each time.
