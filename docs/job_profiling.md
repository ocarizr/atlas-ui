# Job causal profiling and instrumentation cost

The jobs library provides two independent opt-in diagnostics: bounded terminal
task snapshots (`trace_capacity`) and scheduler cost distributions
(`profile_scheduler`). Both default to off. Jobs remains a standard-library-only
package; `jobs_diagnostics` owns Chrome export and logging/profiler adaptation.
No recorder opens storage or runs device/I/O callbacks as CPU jobs.

## Causal snapshots

```cpp
atlas::jobs::job_system_options options;
options.worker_count = 4;
options.trace_capacity = 128;
options.profile_scheduler = true;
atlas::jobs::job_system pool{options};
const auto update = pool.dispatcher().try_run("update", [](atlas::jobs::job_context&) {});
const auto result = update.wait_result();
const auto stopped = pool.try_shutdown();
if (!result.has_value() || !stopped.has_value())
{
    return 1;
}

const auto costs = pool.profile_report();
const auto tasks = pool.trace_report();
const std::array captures{atlas::jobs_diagnostics::causal_capture{tasks, 42}};
const auto status = atlas::jobs_diagnostics::write_causal_trace(output_stream, captures);
if (status != atlas::jobs_diagnostics::trace_status::success) {
    report_export_failure(status);
}
```

Include `atlas/jobs_diagnostics/causal_trace.hpp`. The caller owns the snapshots,
stream and batch/frame identity. Multiple snapshots from distinct runtimes may
share one export. A process-local runtime identity separates otherwise identical
task IDs. Steady-clock epochs align their timestamps; batch IDs supply application
provenance. Do not combine processes' steady clocks as one process timeline.
Duplicate runtime snapshots are rejected before any caller output is written.

The exporter retains queue waits and descendant-join intervals on logical task
tracks, and body durations on runtime/worker tracks. Caller-affine bodies use
separate task tracks because the native snapshot does not identify caller threads.
Suppressed bodies have zero execution duration. Dispatch/completion instants and
paired `s`/`f` flows show explicit prerequisite edges, parent-to-child admission and
child-to-parent completion. These intervals overlap deliberately; logical waits
are not CPU occupancy. Outcome, category, priority, dispatch index, runtime, batch,
task and parent identities accompany events.

Flows use numeric document-local IDs and explicit endpoint instants, with end
binding to the enclosing marker. This preserves attachment points when imported
by [Perfetto](https://perfetto.dev/docs/getting-started/other-formats).

The metadata reports each capture's enabled, pending and dropped counts, plus
known edges whose endpoints are absent. Missing endpoints are never synthesized.
Even zero missing edges does not imply completeness when records were dropped or
remain pending. Snapshots retain terminal tasks only: an in-progress callback has
no invented body end. Malformed UTF-8, nonterminal records, duplicate task IDs,
invalid timing and backward known dependencies are rejected. Check the returned `trace_status` for a specific validation or delivery failure.
Use a stream with its exception mask cleared. A stream configured to throw is
rejected before any bytes are written. A failed write can leave a partial document
in the stream. The source snapshots remain unchanged.

This is a captured causal graph, not an exact scheduler critical-path solver.
Histogram-only mutex observations do not retain lock-owner dependency edges, and
external causes of preemption/parking are not reconstructed. Legacy callbacks and
sealed graphs retain their existing instrumentation contract. The terminal
observer remains useful for shared logging/capture; full causal export uses native
snapshots with explicit prerequisite IDs.

## Scheduler attribution

`profile_report()` reads independent atomic observations without acquiring the
measured scheduler mutex. Concurrent snapshots can contain partially updated
distributions. Idle drains task work, but parked workers can still reacquire the
mutex; stop external producers and call `shutdown()` for quiescent counts.

| Metric | Observed interval |
| --- | --- |
| `lock_wait` | Every measured scheduler mutex acquisition, including condition-wait reacquisition |
| `contended_lock_wait` | The subset whose diagnostic initial `try_lock` failed |
| `lock_hold` | Scheduler mutex ownership after acquisition bookkeeping, excluding parked time |
| `task_preparation` | Task/marker/ready-entry storage, owned labels, body transfer and options |
| `prerequisite_preparation` | Handle validation, deduplication and prepared dependency storage |
| `admission_validation` | Under-lock parent/cycle/shutdown/identity validation |
| `ready_publication` | Ready status/timestamp and eligible queue linkage |
| `queue_selection` | Shared/affine weighted selection and dispatch bookkeeping |
| `parent_join` | Child outcome inheritance and release of its parent's join contribution |
| `completion` | Under-lock terminal publication, trace and successor/join release |

Each distribution contains count, total and maximum wall nanoseconds and 64 fixed
log2 buckets. Bucket zero covers 0..1 ns; bucket n covers 2^n..2^(n+1)-1 ns.
Report quantiles as bucket intervals rather than precise nanoseconds. A zero bucket
can reflect clock resolution, rather than zero cost. Intervals nest: completion
includes successor publication and parent-join work, and mutex
holds include instrumented stages. Do not sum these into CPU utilization.
Payload binding precedes scheduler preparation; the isolated allocation-path probe
below measures it separately. Body execution and arbitrary cleanup outside the
mutex are outside these under-lock distributions.

Notification counters `notify_one` and `notify_all` cover explicit worker
`available` condition calls. `coordinator_notify_all` separately counts broadcasts
to registered idle/drain waits, including affine publication that requires the
origin to pump its mailbox. `coordinator_notify_one` counts targeted task/mailbox
signals. `worker_wait_calls` counts entries into the condition/stop-token wait
machinery; ready workers bypass that machinery. Before the wait-domain separation,
the worker counters also included
coordinator/result and affine waiters; historical totals need that context.
These counters do not count threads actually woken. Worker wait counters distinguish
initially ineligible waits and eligibility checks after mutex reacquisition; predicate
retries without releasing the mutex do not count as wakes. Empty checks include
spurious, unrelated-affinity and shutdown observations. They do not identify why
the OS scheduled a worker. The native recorder's per-worker body totals help
separate work imbalance from contention.

The [notification contract](job_scheduling.md#worker-and-coordinator-notifications)
defines shared-work signal limits, affine broadcasts and coordinator progress.
The [wakeup measurements](job_wakeup_measurements.md) compare both signal domains
and document performance regressions in that earlier implementation. The
[final revision report](job_scheduler_revision_measurements.md) covers the
current targeted waits and the acceptance decision.

Instrumentation is intrusive: diagnostic clocks, relaxed histogram atomics and
the measured `try_lock` path change contention. Fixed histogram storage is
allocated once per enabled runtime and reported separately. Disabled runtimes
skip diagnostic clocks/updates and allocate no histogram storage.
Basic scheduler synchronization and the public statistics/timing contract remain.
Ordinary coordinator task waits use a stack-owned native condition without a
heap auxiliary lock. Profiled task waits use a measured condition adapter, including
its auxiliary allocation, to preserve lock hold/reacquisition attribution. These
intrusive costs are excluded from the uninstrumented primary performance samples.

## Disabled paths and compatibility

Public task labels, identities, weighted dispatch statistics and terminal
`task_handle::timing()` remain available with both optional diagnostics off.
Submission, readiness, start, body-return and terminal clocks implement that
contract; they were not silently removed. Access/cycle/cancellation validation and
ownership/cleanup rules also remain unchanged.

Owned `profile_scope` labels are copied only for an enabled capture. A disabled
`profiler` returns before its recording mutex, and instant/counter/scope producers
avoid optional clock reads. Borrowed `operation_measurement` avoids clock queries when neither destination needs them. Profile-only adapter requests return
null for compiled-out or immutable runtime-disabled capture. A logger-only request
also returns null when its immutable jobs filter rejects debug, warning and error,
the severities emitted by this adapter. Filtering had already bypassed `write`,
so this does not remove filtered-message accounting.

Optional native task records now live behind a pointer, reducing the ordinary
task state's footprint. Enabled native recording pays an additional record
allocation per prepared task. Saturated native recording still prepares metadata
before publication decides capture admission. Measure that tradeoff rather than
claiming every instrumentation mode became faster.

New snapshot fields preserve the existing aggregate prefix, but compiled layouts
have changed. Rebuild jobs, the diagnostics adapter and all matching consumers
together; do not mix old compiled layouts with new headers.
This change does not publish a package or establish production UI budgets.

## Reproducible probes

Build `atlas_jobs_overhead_benchmark` through the `jobs-diagnostics` component.
Its ten modes compare no observer, a no-op observer, disabled capture, filtered
logging, enabled synchronous/asynchronous logging, complete/saturated profiler
capture, native recording and scheduler attribution. The matrix uses 1/4 workers,
1/4 persistent producers, 64 tasks per producer and 0/128 arithmetic rounds.
All outputs equal the same sequential kernel.

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc -B ../atlas-job-profile '-DATLAS_COMPONENTS=jobs;diagnostics;jobs-diagnostics' -DATLAS_PROFILING=on
cmake --build ../atlas-job-profile --config Release --target atlas_jobs_overhead_benchmark
$probe = '../atlas-job-profile/benchmarks/jobs_diagnostics/Release/atlas_jobs_overhead_benchmark.exe'
& $probe > ../atlas-job-profile/job-overhead.xml
& $probe --scopes > ../atlas-job-profile/job-scopes.xml
& $probe --allocation-paths > ../atlas-job-profile/job-allocation-paths.xml
& $probe --trace > ../atlas-job-profile/job-causal.json
& $probe --workload-trace > ../atlas-job-profile/job-range-burst.json
```

Keep the selected configuration's vendor DLLs on PATH. The ordinary timing mode
warms workers/producers with three batches, retains 100 batches, then performs a
separate untimed replacement-new census. Submission is the slowest producer's
batch interval. End-to-end elapsed time includes producer barriers, admission,
dispatch, result/observer waits, handle release and, for async logging, backend
flush. Arithmetic reference checks run afterward. Worker/producer startup is
reported separately; logger/capture setup precedes that interval. Capture resets
occur outside timing; thread-track admission still occurs inside each measured
capture window. Teardown joins the case workers before releasing borrowed outputs,
including after partial admission or a failed callback.

These are batch latency distributions, not individual task P99 latency. Throughput
is batches/second, multiplied by tasks/batch for task throughput. Allocation calls
and requested bytes exclude setup, direct malloc/OS APIs and DLL allocations that
bypass executable replacement new; they are not live bytes or RSS. Capture string
bytes, reserved native record-vector bytes and fixed scheduler-profile storage
are separate retained-memory observations, not a complete process heap census.
Histogram/wakeup totals include warmup, timing, census and shutdown, not just the
timing samples. Native per-worker counts cover the same captured batches.

The allocation-path probe isolates payload binding, context-only roots, one
prerequisite and 64-prerequisite fan-in. Prerequisites are already terminal and
prepared outside each census. Edge-path differences include deduplication and
temporary containers; they must not be mislabeled as a single edge allocation.
The scope probe alternates enabled/disabled owned/borrowed producers with long
labels, collects separate allocation censuses and retains all observations. A
zero-duration sample can reflect clock resolution or a compiled-out probe; its
throughput remains unavailable rather than infinite.

`--smoke`, `--scopes-smoke` and the `jobs-overhead.schema` CTest check correctness,
matrix/schema completeness, capture loss and zero disabled-scope allocations.
They enforce no wall-time threshold on shared CI runners.

Add `--trace-processor <path>` to `python -m scripts.dev.job_profile_report
--validate <benchmark>` for an optional native Perfetto import check. Supply the
CLI explicitly; validation never downloads it. The known trace combines two
runtimes, dependency chains, fan-in and child joins, and requires every flow to
import without errors.

`--workload-trace` captures a separate four-producer burst of 8,192 elements per
producer, grain 32 and eight arithmetic rounds, using the same seeded element
kernel as the uninstrumented range study. It requires exactly 1,028 complete
root/chunk records, zero dropped/pending records and exact output. Native capture
is intrusive; this single burst is not a warmed steady-state timing distribution
or CPU function sampling. Inspect its queue/body/join tracks and causal flows
alongside the separately collected stage histograms. The schema check validates
this export as well as the small dependency/parent graph.

The separate `atlas_jobs_memory_benchmark` executable owns replacement new/delete
with generation-tagged requested-byte ownership. It warms the pool, holds all
workers behind controlled diagnostic latches, fills capacities 64/1,024, checks
1,024 immediate rejections and then drains three recovery waves with one/four
workers. It reports allocation calls, cumulative requested bytes, peak live bytes,
terminal retained bytes and zero live task bytes after handles and worker storage
retire. Pool setup uses a separate generation and must also drain on teardown.
The observer self-check covers default and over-alignment, array requests and
late frees after changing generations.

This fixed-label/payload census excludes observer prefixes, alignment padding,
allocator overhead, CRT/DLL/native allocations and process RSS. Its host handle
array is allocated before the task census. The admission bound counts records,
not arbitrary user payload bytes. The replacement allocator never links into
primary timing executables. Checked-STL configurations can allocate temporary
string proxies while forwarding labels before admission; rejection calls/bytes
are reported separately and must leave no live bytes or admitted records. The
unchecked primary configuration additionally requires zero rejection allocations.
`jobs-memory.smoke` checks ownership/rejection/drain
invariants without timing assertions.

For before/after evidence, keep the workload, sampling parameters and build policy
identical and alternate whole-executable order. Prefer identical benchmark sources;
document any reporting-only changes between revisions.

```powershell
python -m scripts.dev.job_profile_report `
  --before ../atlas-job-reference/benchmarks/jobs_diagnostics/Release/atlas_jobs_overhead_benchmark.exe `
  --after ../atlas-job-profile/benchmarks/jobs_diagnostics/Release/atlas_jobs_overhead_benchmark.exe `
  --runs 7 --machine 'CPU, OS, power policy and build configuration' `
  --output ../atlas-job-comparison
```

The output retains raw XML, binary SHA-256 values, build policy, per-run
distributions and median/min/max paired ratios. Preserve source revisions and
build flags with the hardware report. Use `--policy-comparison jobs_checker` or
`--policy-comparison profiling_compiled` only for an explicit instrumentation-policy
comparison; all other build provenance must still match.

To compile the pre-feature reference, copy
only the benchmark directory and data-only `scheduler_profile.hpp` report header
into an isolated old source tree, add its benchmark subdirectory, and set
`ATLAS_OVERHEAD_BASELINE=ON`. The compatibility harness omits new scheduler APIs
and causal export; its scheduler histograms are zero. Compare the new scheduler
probe against the candidate's uninstrumented mode, not that compatibility mode.

The [original measurements](job_profiling_measurements.md) distinguish measured
improvements, instrumentation perturbation and the limits of that synthetic
probe. The [final revision report](job_scheduler_revision_measurements.md) adds
matched workload traces, separate instrumentation/checker comparisons and
requested-memory measurements. It records the acceptance decision for #35/#39
alongside the consumer goals that did not pass. Synthetic evidence does not
establish consumer speedups or an exact CPU critical path.
