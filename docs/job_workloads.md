# Job workloads and allocation profiling

## Scope and invariants

The reference workload is scheduler-owned test/benchmark support, outside the
production jobs library. It has no UI, storage, ECS, media or gameplay concepts.
An immutable input snapshot feeds parallel map chunks, parallel partial hashes
and an ordered merge. The rolling hash composes partials by their original index;
completion/worker arrival order never defines output order. Unsigned arithmetic
has explicit modulo-2^64 behavior. Inputs and seeds are reproducible.

Each phase's root joins its children before the next dependent phase starts.
A failure drains admitted children, skips dependent phases and does not publish
a final checksum. A completed batch rejects late attempts to reopen that same
state. These are workload scope invariants built on normal jobs/handles, not a
global frame state machine imposed on all clients.

Parameterized native tests compare 1/2/4 workers, empty/small/uneven ranges,
grains, seeds, unchanged snapshots and sparse updates with a full sequential
reference. Sparse tests retain cached values for unchanged items and recompute
only dirty items. Benchmarks use fully dirty input, so reported parallel benefit
is not obtained by doing less transformation work than the reference.

## Tool and invocation

`atlas_jobs_benchmark` is an independent CMake/CI component linking only jobs and
the standard library. CI imports the same-run jobs product and runs phased-workload,
allocation-study, admission-study, range-study, task-storage-study, empty-input,
invalid-argument and help checks. CI checks correctness without timing thresholds. Package delivery
still selects the game/editor/content-tool products; the benchmark is a development tool.

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc '-DATLAS_COMPONENTS=jobs;jobs-benchmark'
cmake --build --preset windows-release --target atlas_jobs_benchmark
./build/windows-msvc/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --size 65536 --grain 512 --rounds 128 --workers 4 --repetitions 7 --seed 42 --machine "reference CPU" > build/jobs-report.xml
```

Use `--help` for flags or `--smoke` for a small phased correctness run. Phased-mode bounds are
0..4,194,304 elements, 1..4,194,304 grain, 1..1,048,576 rounds, 1..256 workers and
1..100 repetitions. Seed is an unsigned decimal integer. `--machine` supplies a
human-readable hardware label, not a machine identifier or a local path.

Use `--allocation-study` alone for the fixed short-task study described below.
Use `--admission-study` alone for persistent competing producers, bounded versus
unlimited admission, saturation/recovery waves and separate allocation censuses.
CI uses `--admission-study-smoke` to run every case once with the same checks and
censuses.
See the [admission guide](job_admission.md) for its schema and recorded results.
Use `--range-study` alone for the [range orchestration experiment](job_range_study.md),
which compares public chunk dispatch with static and dynamically claiming runners.
CI uses `--range-study-smoke` for its shorter correctness matrix.

Use `--task-storage-study` alone to compare roots, chains without callbacks and
registered callbacks. Its [storage and probe guide](job_task_storage.md) defines
batch submission timing, retained handles and separate allocation censuses.
CI uses `--task-storage-study-smoke` with all 24 cases and two timing waves each.

The configurable sizes, seed, repetitions and machine label apply only to the
phased mode; the four fixed study modes use their own matrices.

Use a Release build with `ATLAS_JOB_SANITIZER=OFF` or default AUTO. ASan, coverage,
static-analysis builds and the job checker are validation configurations, not
representative performance measurements. Keep software, power settings and other
machine activity controlled when comparing results. OS worker placement is not
pinned by this tool, including on heterogeneous-core hardware.

## Measurement method

### Phased workload

Inputs and output buffers are prepared outside the measured interval. A persistent
pool is created once, then warmed with the same deterministic data. Samples alternate
sequential-first and parallel-first order. The sequential reference is a simple
fused transform/hash loop. The parallel path includes dispatch, phase boundaries,
scratch copies, partial reduction, completion and handle cleanup. Both produce the
same checksum, but the parallel path performs additional orchestration and passes;
this is a useful baseline, not a claim of identical instruction counts.

Each sample is retained; the summary uses the upper median for even sample counts.
The tool does not assert a speedup or hide slower small cases. Compare sequential
reference, one-worker scheduling, several worker counts and several grains.

Allocation counting and tracing use separate untimed runs, checked against the same
reference. The phased census covers dispatch-to-completion, excluding input
preparation, worker startup and report formatting.

### Short-task allocation study

```powershell
./build/windows-msvc/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --allocation-study > build/jobs-allocation-study.xml
```

The study combines independent roots or per-producer dependency chains with one
or four producers and one or four workers: eight cases in total. Each producer
submits 256 context-only tasks with empty bodies; a chain has 255 edges. A single
producer submits on the calling coordinator thread. Four producers use four new
coordinator threads, joined before waiting for the batch. They write disjoint
handle ranges. All handles are retained until the batch is idle, then released.
Every task must complete successfully. There is no sequential checksum oracle
because these cases measure orchestration without application computation.

Each case creates its own persistent worker runtime and warms it with one batch.
Seven iterations then measure a timed batch followed by a separate untimed census
batch. Both intervals include the handle vector, submission, waits and handle
cleanup; four-producer cases also include producer thread creation/join. Worker
startup and report serialization are excluded. The study does not collect traces
or measure scheduler mutex acquisition directly.

CI runs the study under the existing `jobs-benchmark` label as a correctness smoke
check. The [task/link pool evaluation](job_allocation_measurements.md) records the
historical experiment, measurements and decision to retain the current allocator.

### Allocation counter

The census replaces ordinary/array/aligned C++ new/delete only in this executable.
It counts successful requests routed through those replacements during the
selected interval, including requests on worker and producer threads. Allocations
inside DLLs or direct malloc/OS APIs that bypass replacement new are excluded.
Request and byte totals are neither live memory nor process RSS. The replacement
remains present during timing runs, with counting disabled. Independent external
profiling is appropriate when investigating costs outside this census.

## XML report and interpretation

The phased mode emits `<job_benchmark schema_version="1">` with machine label,
compiler, target system, configuration, hardware thread count, checker mode, case
parameters, checksum, samples and a
bounded trace. Each task includes category, parent/prerequisite IDs, worker,
submission/start/body-end/completion times and scratch reservation statistics.

Per-worker `callback_ns` sums callback wall time. It excludes scheduler/cleanup
work and is not CPU utilization: callbacks that block would still accumulate
wall time. Divide by profile elapsed time only as a callback-occupancy observation.

`leaf_critical_path_lower_bound_ns` sums the longest leaf callback in each of the
three sequential phases. It is a work-only lower bound for this workload. It
excludes parent admission, scheduling, queue contention and cleanup; it is not a
generic exact critical-path reconstruction. Parent bodies may overlap children,
so summing their durations into that path would double-count work.

Scratch reservations are per owning task and are already released on completion.
Summing them reports total scope reservations, not their concurrent process peak.
A child using a parent's resource charges that parent. Traces with dropped or
pending records fail benchmark collection rather than silently producing partial
metrics. [Causal snapshot export and opt-in scheduler cost distributions](job_profiling.md)
provide separate dependency/lock evidence; the phased XML remains a work-only
lower bound. Exact critical-path reconstruction, automatic grain policies and work
stealing remain follow-up work. The evaluated metadata pool was rejected;
the study does not add production task/link pooling.

The short-task mode emits `<job_allocation_study schema_version="1">` with compiler,
configuration, hardware-thread count, checker mode and `tasks_per_producer`.
Its 56 `<sample>` elements identify case, worker/producer counts and zero-based
sample index, then report `elapsed_ns`, `allocation_calls` and `requested_bytes`.
Elapsed time and allocation totals come from separate batches. There is no summary
median, machine label, target-system attribute, checksum or trace in this schema.
Compute per-case medians from samples when comparing runs; the two modes have
different XML roots and attribute names.

Consumer-specific evidence and measurement work are tracked in
[Jobs](https://github.com/ocarizr/atlas-ui/issues/24).

Completion-listener traces additionally distinguish caller-thread and worker-bound
affinity deliveries; caller intervals are excluded from worker occupancy. See the
[notification diagnostics contract](job_callbacks.md).
