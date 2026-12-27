# Frame description allocation measurements

Issue [#49](https://github.com/ocarizr/atlas-ui/issues/49) establishes a baseline
and measures removal of redundant resolved-description copies. Full validation
and the public immutable snapshot contract remain unchanged. No arena or cached
resolution is introduced.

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
same shape with an incomplete triangle in the final draw. The benchmark checks
`recording_errc::rejected_frame` and includes the temporary cleanup. Historical
samples below include the earlier cost of constructing an exception.

The process-wide census observes replacement `operator new` requests in the
executable and its linked Atlas code. It does not measure live/peak heap residency,
deallocations, direct malloc/HeapAlloc calls, driver allocations, GPU memory or OS
commit. Native rows cannot attribute every allocation to resolution. Workloads use
sequential recording and no application workers. WARP rows describe CPU submission
to a software adapter, not hardware GPU performance.

## Initial baseline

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

Snapshot construction already copied caller descriptions and their nested draw
vectors into shared immutable storage; copying an existing `frame_plan` shared
that storage. During every submission, `pass_renderer::impl::resolve` built a
prospective resource-state vector, copied each complete pass into
`resolved_pass::description`, and built a separate resolved draw vector with a
second copy of every packet. Unchanged and sparse frames received the same
complete validation as fully dirty frames.

## Removing redundant copies

Submission now retains one shared immutable snapshot owner until all recording
tasks have joined and resource/pipeline metadata has been published. Resolved
passes and draw bindings hold const references to that pinned snapshot instead
of copying its pass descriptions, nested draw vectors and numeric packets.
Resource and pipeline smart pointers still retain their native allocations.
No per-draw shared-pointer control block or weak-pointer lock is introduced.
Native recording consumes all borrowed CPU parameters synchronously; submitted
command storage and GPU allocations retain their existing fence lifetimes.

Caller-owned mutable descriptions still require a deep copy when constructing
the immutable snapshot. Copying an existing snapshot remains allocation-free.
All references and attachment/resource states are validated anew on every submit.

The same compiler, adapter, dimensions and census produced the following
allocation requests / requested bytes after optimization. Successful counts were
again identical across unchanged, sparse and full input; snapshot and share
counts were unchanged from the baseline.

| Draws | Passes | Submit | Late rejection |
| ---: | ---: | ---: | ---: |
| 64 | 1 | 10 / 6,503 | 3 / 6,287 |
| 1,024 | 1 | 10 / 83,303 | 3 / 83,087 |
| 16,384 | 1 | 10 / 1,312,103 | 3 / 1,311,887 |
| 64 | 8 | 22 / 8,016 | 10 / 6,976 |
| 1,024 | 8 | 22 / 85,128 | 10 / 84,088 |
| 16,384 | 8 | 22 / 1,313,928 | 10 / 1,312,888 |

For 16,384 draws/eight passes, submission requested bytes fell from 9,834,816 to
1,313,928 (**86.64%**), saving 8,520,888 requested bytes per submission. Summing
snapshot construction and submission windows gives 14,161,504 before versus
5,640,616 after (**60.17%** fewer requested bytes per rebuilt frame). This sum
is allocation traffic, not peak or retained memory. Request count fell from 30
to 22 for submission. Late rejection also releases its temporary bindings without
copying packet data.

Submission CPU medians for the largest eight-pass workload were
172,056/171,159/172,351 microseconds for unchanged/sparse/full input after the
change. They remain comparable to the initial WARP observations; no CPU or GPU
speedup is established by this memory optimization.

`--verify-storage` runs the largest eight-pass case and rejects submission census
bytes above `draw_count * sizeof(draw_packet)`. This conservative regression budget
leaves room for binding metadata and native overhead while forbidding the previous
multiple full packet copies. It failed against the original implementation before
the optimization and now passes. Native CTest registers it as
`renderer_frame_storage_budget`; it is not a portable or hardware throughput test.

A future cache must preserve generation and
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

The callback replacement regression submits one snapshot, replaces the caller's
frame owner during joined recording, and verifies that the original pixels are
recorded while the next submission sees the replacement. This exercises the pinned
snapshot lifetime under both native recording and AddressSanitizer.
