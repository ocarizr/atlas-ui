# Frame description allocation measurements

Issue [#49](https://github.com/ocarizr/atlas-ui/issues/49) establishes a baseline
before adopting arenas or cached resolution. Production storage and validation
remain unchanged.

## Reproduction and interpretation

In the initialized Windows developer shell, using the pinned dependencies:

```powershell
cmake --preset windows-msvc "-DATLAS_COMPONENTS=renderer;renderer-jobs"
cmake --build --preset windows-release --target atlas_renderer_frame_benchmark
./build/windows-msvc/benchmarks/renderer/Release/atlas_renderer_frame_benchmark.exe --warp
```

`--snapshot-only` runs CPU ownership measurements without a graphics device.
CTest registers this mode as `renderer_frame_benchmark_smoke`. It checks that the
census sees nested snapshot copies, snapshots have independent draw storage, and
copying their shared owner requires no allocation. The benchmark first verifies
ordinary, array, aligned and nothrow replacement allocation entry points using
the existing jobs benchmark census.

Each row reports independent medians of CPU microseconds, successful C++ allocation
requests and requested bytes across seven observations after two warmups. Sample
storage, output, initial geometry upload, pipeline creation, input mutation,
collection and explicit GPU fence waits are outside measured windows. Snapshot
replacement includes releasing the previous snapshot. Submission may still include
internal native admission or synchronization costs. Census atomics add overhead;
these timings are instrumented observations, not FPS or uninstrumented latency.

The deterministic matrix has 64, 1,024 and 16,384 draws distributed evenly over
one or eight ordered passes, using one 4x4 output and repeated colored triangles.
`unchanged` rebuilds a snapshot without editing its input; `sparse` changes one
draw's red tint; `full` changes every draw's red tint. Mutation is outside the
census; topology, handles and ordering stay fixed. `share` copies the immutable
owner. `submit` includes full validation, resolution and sequential native
recording/submission; it does not isolate resolution. `reject_late` measures the
same shape with an incomplete triangle in the final draw, including exception
construction and temporary cleanup.

The process-wide census observes replacement `operator new` requests in the
executable and its linked Atlas code. It does not measure live/peak heap residency,
deallocations, direct malloc/HeapAlloc calls, driver allocations, GPU memory or OS
commit. Native rows cannot attribute every allocation to resolution. Workloads use
sequential recording and no application workers. WARP rows describe CPU submission
to a software adapter, not hardware GPU performance.

## Current copy paths and decision

Measured on Windows x64 on 2026-12-03, MSVC 19.44.35229.0 Release, Microsoft
Basic Render Driver (WARP), debug layer disabled. The table gives allocation
requests / requested bytes. Each successful row had identical medians for
unchanged, sparse and full updates. Shared snapshot copies were 0 / 0 throughout.

| Draws | Passes | Snapshot | Submit | Late rejection |
| ---: | ---: | ---: | ---: | ---: |
| 64 | 1 | 3 / 17,095 | 11 / 39,934 | 4 / 39,718 |
| 1,024 | 1 | 3 / 270,535 | 11 / 615,934 | 4 / 615,718 |
| 16,384 | 1 | 3 / 4,325,575 | 11 / 9,831,934 | 4 / 9,831,718 |
| 64 | 8 | 10 / 17,896 | 30 / 42,192 | 18 / 41,152 |
| 1,024 | 8 | 10 / 271,648 | 30 / 618,816 | 18 / 617,776 |
| 16,384 | 8 | 10 / 4,326,688 | 30 / 9,834,816 | 18 / 9,833,776 |

Requested bytes scale with total draws even when only one draw changes. With
16,384 draws/eight passes, snapshot CPU medians were 734.6/861.8/940.8 microseconds
for unchanged/sparse/full input, and submission medians were
169,580/171,028/174,494 microseconds. These are single-run instrumented WARP
observations collected alongside local validation work, with no isolated timing
environment or performance thresholds. They support an allocation baseline,
not a speed comparison between dirty patterns.

`frame_plan` constructs a shared immutable vector of pass descriptions by value;
each pass contains its own copied draw vector. Copying an existing `frame_plan`
shares that immutable storage. During every submission, `pass_renderer::impl::resolve`
builds a prospective resource-state vector, copies each complete pass into
`resolved_pass::description`, and builds a separate resolved draw vector. Unchanged
and sparse frames receive the same complete validation as fully dirty frames.

The baseline retains this behavior. A future cache must preserve generation and
provenance checks, attachment initialization, descriptor/resource lifetimes and
ordering even when the immutable snapshot is reused. An arena must release all
temporary ownership after validation or recording failure and retain in-flight
native storage through its fence. Allocation request counts alone do not justify
either change.

## Correctness coverage

The native `dirty_frame_test` variations cover unchanged, one-draw and fully dirty
caller descriptions with a late invalid draw. They check that earlier passes do
not execute, the queue fence and resource state stay unchanged, target pixels are
preserved, and the previous immutable snapshot can still be submitted unchanged.
Existing renderer tests cover invalid/stale/foreign handles, capacity failures,
resource retirement and attachment contracts. Renderer-jobs tests cover cancelled
or incomplete recording, stopped scheduler admission, recovery after failure and
fence-retained recording contexts. Run both component labels; the CPU benchmark
smoke alone does not validate these native contracts.
