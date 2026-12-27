# Parallel renderer recording

The renderer coordinator validates the entire immutable frame before scheduling
CPU recording. It retains resource ownership and submits command lists in frame
order only after all recording work joins. The core library owns no worker pool
or dedicated render thread. `atlas::renderer_jobs` adapts an application-owned
job dispatcher to the joined `recording_executor` contract.

`recording_options` bounds batch count and requires a minimum average draw count
before adding parallel batches. Small workloads record directly on the coordinator.
Each batch owns its allocator, command list and attachment descriptor heaps until
the frame fence completes. Contiguous sections preserve pass/draw order; only the
first section performs attachment loads and only the last performs stores.

## Application usage

```cpp
atlas::jobs::job_system workers{4}; // One pool owned by the application.
atlas::renderer_jobs::executor recording{workers.dispatcher()};
atlas::renderer::pass_renderer renderer{resources};
const auto done = renderer.try_submit(frame, recording,
    {.min_draws_per_batch = 4096, .max_batches = 4});
if (!done.has_value()) {
    return false;
}
```

Create the pool once and share its dispatcher with other consumers. Game and
editor inject an adapter backed by their application pool into their UI rendering
paths. Frames below the grain threshold stay on the coordinator. Core users
can link only `atlas::renderer` and call `try_submit(frame)` without linking jobs.

The default grain is conservative and configurable, not an online timing model.
At runtime the planner uses total draw count and the supplied grain/batch cap;
it does not guess a universal threshold from hardware concurrency. Set
`pass_limits.max_recording_batches` to bound retained native contexts and choose
`recording_options.max_batches` within that capacity. A count of one forces
sequential recording. `last_recording()` reports actual lists, worker batches and
draw counts; failures leave the last successful statistics intact.

Software adapters default to sequential recording even above the grain threshold,
avoiding competition with a CPU rasterizer. Set `allow_software_parallel = true`
only for calibration, correctness testing or a measured beneficial software
workload. Capability is cached at construction; frame submission does not copy
adapter descriptions to make this decision.

## Ownership and synchronization

| Role | Responsibility |
| --- | --- |
| Application composition | Own thread/pool lifetimes, dispatcher policy, window events and frame handoff |
| Graphics coordinator | Validate inputs, reuse contexts, join CPU recording, submit/present, publish fences and collect completed work |
| Recording workers | Read resolved immutable inputs and exclusively record their assigned command lists |

Partitions preserve all original draw/pass order, including clear-only passes.
A large single pass can span several lists. Each list establishes the graphics
bindings required by its first draw. Within each pass, only the first section performs
attachment transitions/clears, and only the last performs stores/discards.
Per-draw input transitions come from whole-frame state simulation. CPU completion
order never changes GPU submission order. All lists enter one ordered queue
submission and share one completion token.

Each native recording context owns a graphics binding cache. Consecutive draws
and pass sections on the same list reuse unchanged pipeline, root signature,
vertex/pixel constants, texture table, viewport, scissor and vertex input bindings.
Triangle topology is established once per list containing draws. Attachment operations,
resource transitions and draw order remain explicit. A changed root signature
invalidates all root arguments, including when returning to an earlier signature;
a pipeline change with the same root signature object preserves them. Constant comparisons
use their exact DWORD payloads. The coordinator clears the cache after every list
reset, and independent lists never inherit bindings from each other. Optional pixel
constants and texture tables are emitted only when required by a draw. An absent
optional argument is forgotten by the cache without emitting a native unbind;
using it again establishes its binding. The shader-visible descriptor heap is fixed
for the recording task; introducing heap changes or external
command recording requires explicit invalidation. See the
[state binding measurements](renderer_state_bindings.md).

Each in-flight frame retains its command lists, allocators and attachment heaps
until its fence completes. The coordinator retains one shared snapshot owner through
joined recording and metadata publication. Resolved bindings borrow its immutable
pass descriptions and draw packets; these CPU references do not escape submission.
Pool metadata uses the device PMR resource; temporary partitions, resolved binding
vectors and task bookkeeping use normal CPU allocation.
Native task status objects are isolated on 64-byte boundaries. Recording borrows
already retained resource/pipeline pointers instead of updating shared reference
counts per draw. This does not guarantee absence of false sharing in caller data
or vendor implementations.

The executor interface is synchronous. `execute()` returns a `recording_result`
and joins every accepted task before returning. Borrowed task pointers must
remain in that scope. Success requires each task to run once through
`try_run()`. Before GPU execution the coordinator rejects omitted or failed
tasks. `try_submit()` also rejects a failed executor result before publishing
a fence or prospective state. An executor must still join all of its threads.

The jobs adapter checks `jobs::is_coordinator_thread()` before admission,
preserves dispatcher priority and stop tokens, and joins accepted ranges
on every outcome. Workers, executing callbacks and terminal observers cannot
admit borrowed work. Cancellation checks surround recording batches. An active
native recording body finishes and submitted GPU work retains its lifetime.
Workers perform no storage access, presentation, queue submission or GPU waits.

Coordinator waits may pump origin-thread callbacks. A store transaction guard
rejects reentrant store/pipeline operations while resolved work is recording.
Defer those operations to a safe coordinator point. The guard releases on success
or failure. Destroying the currently submitting renderer violates its lifetime
contract and terminates.

A coordinator callback can replace the caller's `frame_plan` owner without changing
the currently submitted snapshot. This lifetime guarantee does not permit concurrent
assignment to the same `frame_plan` object from another thread. Reuse or share an
existing immutable snapshot for unchanged content instead of rebuilding nested draws.

Inherited diagnostics expose `renderer.record.batch` on recording threads and
`renderer.record.join` on the coordinator under `ATLAS_PROFILING=auto|on|off`.
These are CPU scopes, not GPU timestamps. Failures retain operation labels and
the job system's named original-cause diagnostics.

## Calibrated GPU timeline

With compiled and injected profiling enabled, each submitted frame has a fresh
`GetClockCalibration` GPU/QPC anchor. A measured QPC/steady-clock bridge aligns it
with CPU and job events without assuming common epochs. After the existing frame
fence completes, collection samples another anchor and rejects reversed,
out-of-bracket, stale (over 60 seconds), or drifting clock pairs. The maximum
endpoint discrepancy is 2 ms plus both CPU bridge widths; either bridge exceeding
1 ms is rejected. These are capture rejection tolerances, not an accuracy guarantee.
GPU clocks can pause during idle. No stable-power setting or GPU wait is added.
See Microsoft's [timestamp and calibration contract](https://learn.microsoft.com/en-us/windows/win32/direct3d12/timing).

`renderer.gpu.frame` and zero-based `renderer.gpu.pass.<index>` are complete
intervals on `Device queue <queue identity>`, separate from CPU threads. Pass boundaries
span the first and last ordered sections even when different workers record them.
`renderer.record.batch`, `renderer.record.join` and `renderer.queue.submit` carry
the frame's `id` and `origin: renderer.frame`; GPU pass events carry that frame as
`parent_id` and have distinct renderer identities. Job observer events retain
their own job identities. Correlate their original thread and body intervals with
the enclosed recording scopes; renderer IDs are not job IDs. Inject the same
profiler into the renderer and `jobs_diagnostics::make_observer` for one timeline.
The `renderer.queue.gpu` flow connects the original coordinator submission instant
to the calibrated GPU start using an export-local numeric flow ID assigned to the
`(renderer.frame, frame id)` pair. Numeric track IDs keep CPU and device queues
separate in Perfetto; device identity and producer provenance remain in arguments.
Mappings preceding CPU submission are rejected. Both flow endpoints are deferred
until successful collection, so cancelled recording creates no dangling GPU link.

Each in-flight frame owns at most 130 queries and 1040 readback payload bytes:
one frame pair and 64 pass pairs. Additional passes still render and increment
`gpu_timing_statistics::dropped_intervals`. Query allocation/readback failures,
invalid timestamps, rejected calibrations, cancelled recording and rejected trace
events also count as lost intervals. `calibration_failures` counts frames whose
alignment was rejected, `cancelled_frames` counts abandoned instrumented frames,
and `completed_passes` counts exported pass intervals. Inspect these statistics
alongside profiler loss/error counts; a partial capture is not a complete chain.
The `renderer.gpu.duration_us` counter and completed-frame duration remain available
when valid GPU ticks cannot be aligned to CPU time. Its timestamp denotes collection.

Call `pass_renderer::collect()` after fence completion, before exporting. Collection
does not wait and consumes a sample once, before context reuse. Failed/cancelled
recording releases optional capture ownership without reading unsubmitted queries.
Disabled captures allocate no query/readback resources. The known-chain WARP test
checks joined job bodies, queue submission, frame/pass identity and GPU ordering;
clock tests cover drift, stale anchors and large tick offsets. These observations
provide measurement infrastructure and do not claim a throughput improvement.

Local Windows x64 validation on 2026-12-06 also used an installed-library Debug
consumer on a GeForce RTX 5070 Ti and WARP, with native validation active. Each
capture contained 20 frames, 80 pass intervals and 20 CPU/GPU flow pairs, with
zero calibration failures, query/capture losses or native debug errors. JSON
inspection verified numeric tracks/flow IDs, distinct CPU/GPU tracks, frame/pass
parent identities and submission-to-GPU ordering. This small four-pass workload
waited between frames; it validates correlation rather than GPU throughput.

Both captures were also imported into Perfetto Trace Processor v59.1. Its `slice`
table contained 20 GPU frames and 80 GPU passes per capture, and its `flow` table
reconstructed all 20 `renderer.queue.submit` to `renderer.gpu.frame` connections.
No nonzero error/fatal importer statistics were reported. Check reconstructed
connections rather than only checking that JSON contains flow endpoints:

```sql
SELECT source.name AS source, destination.name AS destination, COUNT(*) AS count
FROM flow
JOIN slice AS source ON source.id = flow.slice_out
JOIN slice AS destination ON destination.id = flow.slice_in
GROUP BY source.name, destination.name;
```

## Measurement and validation

Build `atlas_renderer_benchmark` in Release and run directly for hardware or with
`--warp`. Rows cover 64/1024/4096/16384 draws, one/eight passes and one/two/four
maximum batches. Parallel measurements use an explicit grain of 1024 to explore
the crossover and opt into software parallelism without changing production
defaults. Each row is the median of seven timed iterations after two warmups.
Input construction, shader compilation and explicit GPU waits are outside the
interval; validation, recording,
CPU join and queue submission are inside it. Use an otherwise idle host. Driver,
CPU, pipeline changes and other pool consumers change the crossover; this is not
an FPS or GPU-throughput benchmark.

Illustrative local measurements on Windows x64, Release, four workers, with the
debug layer and capture disabled (2026-11-02):

| Adapter | Draws / passes | One list, CPU microseconds | Four lists, CPU microseconds |
| --- | --- | --- | --- |
| GeForce RTX 5070 Ti | 4096 / 1 | 1092.2 | 875.3 |
| GeForce RTX 5070 Ti | 16384 / 1 | 3971.3 | 3283.2 |
| GeForce RTX 5070 Ti | 16384 / 8 | 4316.3 | 3423.8 |
| WARP | 4096 / 1 | 38539.3 | 37294.0 |
| WARP | 16384 / 1 | 151644.0 | 165819.0 |

These historical observations predate the graphics binding cache. They motivated
configurable batching and the software fallback, and do not describe current binding
cost. See the [current before/after comparison](renderer_state_bindings.md).
Neither set of observations is a portable performance guarantee or automated threshold.

Tests compare full WARP images with a sequential reference, including blending,
cross-pass dependencies and reversed CPU recording. Controlled gates check worker
overlap, capacity and fence-protected reuse. Failure, cancellation, incomplete work,
worker misuse and callback reentrancy are rejected before GPU execution. Profiling
is checked with capture enabled and compiled out. SDK-free builds exercise portable
contracts and the jobs adapter. ASan/static analysis do not replace race detection;
native Windows ThreadSanitizer remains unavailable.

The backend follows Microsoft's [parallel recording ownership](https://learn.microsoft.com/en-us/samples/microsoft/directx-graphics-samples/d3d12-multithreading-sample-win32/)
and [command-list submission contracts](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandqueue-executecommandlists).

## Application integration

The application-owned render coordinator creates and destroys graphics services;
main retains native message ownership. Synchronized presentation leases and bounded
immutable packets support resize/suspend/close while main continues pumping.
Worker recording uses the same application pool and is distinct from persistent
render coordination. See [render-host contracts](render_host.md).
