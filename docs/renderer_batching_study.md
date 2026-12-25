# Adjacent geometry and instance batching study

The UI paint adapter already coalesces adjacent quads with equal pipeline,
texture, scissor, tint and pixel parameters. It uploads six 36-byte vertices per
quad and never sorts transparent geometry. The generic pass backend emits one
native draw per resulting packet. Counting painted quads as production draw calls
therefore overstates the opportunity for further draw reduction.

This native experiment compares four representations of the same ordered
rectangles, without changing production rendering or the public packet ABI:

| Strategy | Geometry per quad | Draw calls |
| --- | --- | --- |
| packets | Six expanded vertices, 216 bytes | One per quad, uncoalesced reference |
| adjacent | Six expanded vertices, 216 bytes | One per adjacent state run, current UI representation |
| indexed | Four vertices and six 32-bit indices, 168 bytes | One per adjacent state run |
| instanced | One 36-byte rectangle record, procedural six-vertex shader | One per adjacent state run |

Indexed geometry reduces logical geometry bytes by 22.2%; the restricted instance
ABI reduces them by 83.3%. Neither alternative reduces draws beyond the existing
adjacent representation. Allocation alignment, allocator reservation and transfer
staging are not included in these byte counts. The instance ABI supports these
axis-aligned, uniformly colored rectangles; it cannot represent arbitrary
per-corner colors, deformed quads or the complete material/transform ABI.

## Reproduction and measurement boundaries

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc '-DATLAS_COMPONENTS=renderer'
cmake --build --preset windows-release --target atlas_renderer_batching_study atlas_renderer_tests
./build/windows-msvc/benchmarks/renderer_batching/Release/atlas_renderer_batching_study.exe
./build/windows-msvc/benchmarks/renderer_batching/Release/atlas_renderer_batching_study.exe --warp
./build/windows-msvc/benchmarks/renderer_batching/Release/atlas_renderer_batching_study.exe --warp --smoke --debug
ctest --test-dir build/windows-msvc -C Release -L renderer --output-on-failure --no-tests=error
```

`--debug` requires the native debug layer; the default disables it for timing. The report
identifies the actual adapter, software status and validation status. `--smoke`
uses 64 quads and three measured samples; the full run uses 64/1024/4096 quads and
21 measured samples. Four warmups precede each series. Strategy order rotates
between samples; each sample completes its GPU fence before the next starts.
No timing threshold is imposed in CI.

The component's common build targets are `atlas_renderer` and `atlas_renderer_tests`.
Native renderer tests depend on the study executable so their labelled smoke test
is always built. `windows-portable` omits that dependency and the native study;
it builds and runs the SDK-free renderer contracts without requesting a missing
native target.

All scenarios use a 1024 by 1024 RGBA8 target and groups of four overlapping
translucent rectangles with different colors. `alpha` has one compatible run;
`texture-clip-runs` changes sampled resource and scissor every 16 quads;
`texture-clip-breaks` changes them every quad; `depth-alpha` changes scissor every
16 quads and enables D32 less-equal testing/writes with alternating near/far layers.
These are reproducible UI geometry fixtures, not complete application frames.

`prepare_cpu_us` measures CPU allocation and geometry generation, excluding
destruction. `submit_cpu_us` measures allocator/list reset, attachment setup,
binding-cache traversal, draw recording, close, queue execution and fence signal.
It excludes GPU wait, uploads, shader compilation, readback and public renderer
validation/resource resolution. `draw_gpu_us` uses queue timestamps around draw
binding setup and the draw loop, excluding attachment clears and query resolution. Timings
are medians in microseconds. They are not end-to-end UI latency or FPS.

The expanded and indexed paths use the production pipeline factory and binding
cache. The instance path uses a private shader/input layout and the same blend,
depth, sampler and output format settings. Its specialized vertex shader also
omits the generic matrix/tint operations because the fixture has pretransformed
positions and vertex colors. GPU comparisons therefore include that specialization,
not just a change in draw representation. Geometry uploads finish before timing;
logical byte reductions do not establish upload-time savings. Static geometry and
per-sample fences omit sustained upload pressure and frames in flight.

## Correctness and boundaries

Every scenario/size compares the complete readback byte-for-byte against the
uncoalesced reference before timing. An additional check rejects an unpainted
reference. Geometry tests reconstruct the original triangle order and exact
attributes from indexed and instance records, including the maximum fixture size.
Invalid empty/oversized geometry is rejected before native allocation.

Every representation also rejects an already requested stop before recording and
checks that the submission counter, queue fence and full color image did not
change. Subsequent timed work exercises successful reuse. The coordinator waits
before resetting its allocator; destruction drains the queue after failed submissions.
This local stop check is not cancellation of already submitted GPU work.

Runs stop at every texture/scissor boundary and are never sorted. One experiment
submission has a single pipeline, geometry buffer and attachment set, so no merge
crosses a pipeline, buffer, pass, attachment or command-list boundary. This does
not establish that arbitrary custom shaders are mergeable: draw-local system
values such as primitive IDs can change when draws are joined. Generic production
packets remain unchanged. Existing renderer/renderer-jobs tests retain responsibility
for validation failures, worker cancellation, joined recording, resource retirement
and failed-context cleanup.

## Local measurements and decision

Measured on 2026-12-07, Windows Desktop x64, MSVC 19.44.35229 Release, using
NVIDIA GeForce RTX 5070 Ti and Microsoft Basic Render Driver (WARP). Two full
runs per adapter completed sequentially after Atlas builds/tests had stopped,
with native validation disabled for timing. Every row below has 4096 quads.
Ranges are the minimum/maximum of the two run medians, each based on 21 samples;
they are not confidence intervals. CPU scheduling, clocks and driver behavior
still affect these short intervals.

Hardware observations, microseconds:

| Scenario | Strategy | Draws | Submit CPU | Draw GPU |
| --- | --- | --- | --- | --- |
| alpha | packets | 4096 | 80.1–85.4 | 15.424–15.616 |
| alpha | adjacent | 1 | 23.2–43.8 | 15.200–15.328 |
| alpha | indexed | 1 | 24.8–35.8 | 15.264–15.424 |
| alpha | instanced | 1 | 23.4–32.1 | 15.200–15.296 |
| texture-clip-runs | packets | 4096 | 113.7–114.6 | 15.360–15.584 |
| texture-clip-runs | adjacent | 256 | 45.4–47.9 | 15.200–15.360 |
| texture-clip-runs | indexed | 256 | 46.2–46.3 | 15.168–15.328 |
| texture-clip-runs | instanced | 256 | 44.1–46.9 | 15.296–15.456 |
| texture-clip-breaks | packets | 4096 | 150.5–158.7 | 17.056–17.792 |
| texture-clip-breaks | adjacent | 4096 | 151.7–158.1 | 17.056–18.144 |
| texture-clip-breaks | indexed | 4096 | 155.5–163.7 | 17.184–18.592 |
| texture-clip-breaks | instanced | 4096 | 154.2–157.4 | 19.936–20.256 |
| depth-alpha | packets | 4096 | 94.1–102.4 | 13.056–13.536 |
| depth-alpha | adjacent | 256 | 39.7–41.1 | 12.416–12.576 |
| depth-alpha | indexed | 256 | 38.7–42.4 | 12.512–12.736 |
| depth-alpha | instanced | 256 | 34.8–41.3 | 12.672–12.960 |

Selected WARP observations, microseconds:

| Scenario | Strategy | Draws | Submit CPU | Draw GPU |
| --- | --- | --- | --- | --- |
| alpha | packets | 4096 | 14349.9–14959.1 | 15056.4–15814.6 |
| alpha | adjacent | 1 | 49.2–52.1 | 1172.7–1174.3 |
| alpha | indexed | 1 | 38.5–41.3 | 1100.8–1109.2 |
| alpha | instanced | 1 | 36.8–37.0 | 1233.2–1244.5 |
| texture-clip-runs | packets | 4096 | 14121.5–15112.8 | 16241.0–17154.5 |
| texture-clip-runs | adjacent | 256 | 1088.1–1162.4 | 3039.3–3179.3 |
| texture-clip-runs | indexed | 256 | 1076.4–1143.2 | 3034.4–3138.6 |
| texture-clip-runs | instanced | 256 | 1023.5–1100.0 | 3000.3–3147.5 |

WARP executes a CPU rasterizer, so its large submission reductions are not a
hardware GPU throughput claim. With a boundary every quad, all WARP strategies
still emitted 4096 calls and had submit medians between 27762.5 and 28585.1 us;
no batching opportunity existed.

For 4096 quads, the hardware runs' preparation medians were 132.3–133.0 us for
expanded adjacent geometry, 97.3–97.8 us for indexed geometry and 10.7–11.7 us for
instances. Logical geometry footprints were respectively 884736, 688128 and
147456 bytes. These are useful CPU preparation/byte reductions for the restricted
fixture, separate from native submission and GPU cost.

The decision is to retain the existing adjacent UI coalescing and generic packet
ABI. The draw-count and CPU submission benefit comes from joining compatible
neighbors, which production UI already does. Indexed geometry and specialized
instances add no further draw reduction. Hardware GPU times did not show a
consistent improvement over current adjacent geometry; the instance path was
slower in the boundary-heavy textured scenario despite its simpler shader.
These observations do not establish a general indexed/instanced production win
or an end-to-end UI speedup. The experimental target preserves the alternatives
for reproducible comparison without changing shader semantics for existing callers.

Local validation completed with 204 MSVC Release CTests across renderer,
renderer-jobs, ui-renderer, renderer-content and render-host; 130 clang-cl Debug
renderer CTests; and 154 pytest checks for impact, architecture and component/build
contracts. The clang-tidy build, renderer formatting/documentation and repository
checks passed. Full hardware and WARP runs also passed exact pixels for every
scenario/size with the required native debug layer and zero native errors.
ASan and coverage were not run for this experiment. These results cover the
fixture and existing suites, not arbitrary material shaders or complete UI frames.
