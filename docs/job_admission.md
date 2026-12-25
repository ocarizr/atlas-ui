# Job admission and backpressure

The composition root can bound scheduler metadata with
`job_system_options::max_admission_records`. Zero retains unlimited admission and
skips reservation atomics/leases. All dispatchers, priorities, legacy callbacks,
sealed graphs, children, continuations and completion notifications share the
same budget. The limit is immutable for the runtime's lifetime. Rebuild linked
consumers after updating these public option/statistics/handle layouts.

```cpp
#include <atlas/jobs/job_system.hpp>

int main()
{
    atlas::jobs::job_system_options options;
    options.worker_count = 4;
    options.max_admission_records = 4096;
    atlas::jobs::job_system runtime{options};
    if (!runtime.initialization().has_value())
    {
        return 4;
    }
    auto work = runtime.dispatcher().try_fence("ready", {});
    const auto admission = work.admission();
    if (const auto* error = admission.error_if())
    {
        // The coordinator can choose to retry temporary overload later.
        return error->code == atlas::jobs::job_errc::capacity_exceeded ? 1 : 2;
    }
    return work.wait_result().has_value() ? 0 : 3;
}
```

## Charged units and lifetime

| Submission/storage | Records reserved before scheduler preparation |
| --- | --- |
| Independent direct task or legacy callback/result | 1 |
| Direct prerequisites | 1 per supplied handle, including duplicate/terminal handles |
| Attached child | Task/prerequisite cost plus 1 parent join marker |
| Continuation | 1 task plus 1 source prerequisite |
| Root completion notification | 1 task plus 1 source prerequisite |
| Child completion notification | Task/source cost plus 1 parent join marker |
| Sealed graph snapshot | All nodes plus unique graph edges; an empty result reserves 1 |
| `parallel_for` | 1 root; each admitted chunk costs 2 as an attached child |

Empty ranges invoke no user function; single-grain ranges invoke it inside their
root. Neither needs child records. A context-submitted range has the additional
attached-root join cost. For example, an independent range with eight chunks
needs 17 records (one root and eight task/join pairs), before allowing for other
work or retained results. A child's marker can remain charged even when that
child finishes before the last chunk is submitted. Choose capacity for the
retained scope, not just the number of callbacks executing at once.

Reservations cover preparation, accepted execution, cleanup and retained results.
Copies of a handle share the reservation rather than charging again. Completion
alone does not return capacity: handles, failure propagation and dependency/join
markers can keep storage alive. A completed child's marker remains charged until
its unfinished parent releases its cycle metadata. This conservative lifetime
prevents a producer from bypassing the bound by discarding completed child handles
while accumulating parent edges. All members are destroyed before the final
reservation is returned; retained results can safely outlive the runtime.
Each submission's reservation is indivisible: a surviving marker retains the
whole reservation, including that submission's prerequisite/join charges, even
if its task object has already been destroyed.

Direct tasks retain this charge inline in their existing cycle marker, shared
by task/result and parent/dependency ownership. No additional heap lease is
required. Legacy independent callbacks/results and graph snapshots retain their
shared heap leases. These are storage mechanisms, not different charged units.

Dropping handles and draining accepted work with `wait_idle()` returns capacity
when no result/failure/marker owners remain. Bounded mode includes worker/caller
dispatch storage cleanup in idle/shutdown draining. Concurrent producers can
immediately consume returned capacity, so idle is not an exclusive reservation.

`job_statistics` exposes the following independent atomic observations. They do
not form an atomic reservation or promise that the next request will fit.
Unlimited mode reports zero for all four fields.

| Field | Meaning when capacity is enabled |
| --- | --- |
| `admission_capacity` | Immutable configured record limit. |
| `admission_records` | Records reserved for preparation, execution, cleanup or retained metadata. |
| `admission_peak` | Lifetime high-water reservation count, including preparation that later fails. |
| `admission_rejected` | Requests rejected because the complete reservation did not fit. Validation, shutdown or allocation failures after a successful reservation do not increment it. |

Capacity rejection can precede other submission validation, including
shutdown/invalid-input errors. These counters measure records rather than tasks:
they do not participate in `submitted = queued + running + waiting + completed`.

## Overload, rollback and progress

Reservation uses one shared atomic record counter, outside the scheduler mutex.
Reservation either acquires the entire request or declines it immediately.
The handles from `try_run`, `try_after`, `try_fence`, `try_spawn`,
`try_parallel_for`, `submit` and `submit_graph`
report `capacity_exceeded` through `admission()` when the request does not fit. Lease allocation failure returns its reserved
records. Later validation, callback-copy, allocation or shutdown failures destroy
prepared storage and return its reservation without changing accepted counts or
parent joins. Cleanup stays outside scheduler locks.

A sealed graph is reserved and snapshotted as one operation. Rejection never
publishes a subset of nodes. Explicit incremental child calls admit individually.
Built-in ready range fan-out prepares groups of at most eight children on the
worker stack and publishes each prepared prefix under one commit lock. Capacity
is still reserved per child; a group is not an indivisible budget unit. A later
preparation, capacity or identity failure publishes the earlier prepared children,
releases the rejected remainder and preserves registration/error ordering. A
failure while buffering labels/callables also flushes its earlier buffered prefix.
No worker waits for capacity. A range that exhausts admission returns
`capacity_exceeded` from `wait_result()` after previously accepted children
join and owned payloads retire. Their disjoint writes remain visible.
Callers can inspect direct submissions through `admission()` and choose a fallback.
The scheduler never executes rejected
work inline. Inspect `outcome()` and `failure_name()` for the selected cause.

One active range scope can additionally hold at most eight buffered callable/label
requests before their task-record reservations. These are fixed stack slots;
their owned labels or nontrivial binding storage can allocate before reservation,
just as individual API input binding can. The record limit does not bound those
user-dependent bytes or worker stack storage. The measured fixed-label metadata
census and its exclusions are in the [revision report](job_scheduler_revision_measurements.md).

The same rule applies to notifications and continuations: registration itself can
fail, and already accepted registrations still drain. Children admitted during
shutdown remain subject to capacity. Accepted cleanup never needs a new
reservation. No worker, callback or observer may wait or spin for capacity that
its own descendants/results must release. Release unused handles promptly and
size composition-root limits for the retained dependency frontier, not just the
worker count. Priority does not reserve emergency capacity.

UI paint and renderer recording adapters retain their scoped joins when partial
fan-out fails. They report the failure before returning borrowed storage. The
streamer retires root-admission failures through the read ticket without invoking
the delivery callback; partial memory-copy fan-out reports an error through the
accepted delivery path after accepted copy bodies finish their byte accesses.
This is not a guarantee that every copy job has published terminal status or
released its scheduler reservation before the read ticket is ready. Tests exercise
recovery for all three consumers.

## Memory boundary

This is a bound on scheduler record cardinality, not total process bytes. It
includes retained results and dependency storage, with conservative overcharging
for duplicate/terminal prerequisites. Arbitrarily large labels, captured legacy
functions, client input/payload allocation and graph builders
remain client-controlled. Typed input wrappers can be constructed before the
scheduler receives a request, including rejected requests. Applications must
bound those sizes separately.

Scratch remains governed by the per-task scratch budget; traces and sanitizer
reports retain their existing independent capacities. Persistent workers and
per-producer notification mailboxes add overhead governed by worker/producer
count. Allocator metadata/caches, stacks and vendor/runtime allocations are not
record bytes. A fixed workload with bounded payload/label sizes now has bounded
concurrent scheduler storage, without claiming a universal byte limit.

## Reproducing the admission study

From a Developer PowerShell at the repository root, configure an external build
directory and run the fixed study:

```powershell
. ./scripts/initialize_toolchain.ps1
$admission_build = Join-Path (Split-Path -Parent $PWD.Path) 'atlas-admission-build'
cmake --preset windows-msvc -B $admission_build '-DATLAS_COMPONENTS=jobs;jobs-benchmark'
cmake --build $admission_build --config Release --target atlas_jobs_benchmark atlas_jobs_tests
& "$admission_build/benchmarks/jobs/Release/atlas_jobs_benchmark.exe" --admission-study > "$admission_build/admission.xml"
ctest --test-dir $admission_build -C Release -L '^(jobs|jobs-benchmark)$' --no-tests=error --output-on-failure
```

The XML root records compiler, configuration, hardware thread count and attempts.
Each `sample` records capacity,
producer count, recovery wave, accepted tasks, attempts/second, P50/P95/P99
submission latency in nanoseconds and peak records. Each `census` reports fill
allocation requests/requested bytes and allocations during 1024 overload attempts.
CI uses `--admission-study-smoke`, which runs the full case matrix once and keeps
all recovery waves and both allocation censuses. The checks cover accepted counts
and record cleanup without comparing performance measurements.

One or four persistent producers compete with four persistent workers. Each
configuration warms with one 1024-attempt wave and measures three waves, retaining
all accepted results until the wave drains. Seven repetitions alternate capacity
order. Capacity 0 disables accounting; 4096 is unsaturated, 1024 reaches capacity
and 64 rejects 960 of 1024 attempts. The throughput interval includes producer
release/submission rendezvous; individual latency covers the submission call.
Neither includes the later coordinator join/result release. Latency at capacity
64 combines accepted and rejected attempts and is not comparable as successful
task throughput. Allocation censuses run separately, with one worker, preallocated
handle storage and short fixed labels. Requested bytes are cumulative allocations,
not live bytes or process working set; Debug iterator/label machinery may allocate
even on rejection. Compare performance only in uninstrumented Release builds.

This extends the short-task baseline shape from the
[allocation study](job_allocation_measurements.md). It does not establish the
consumer improvement targets or end-to-end frame budgets owned by
[JOB-02](https://github.com/ocarizr/atlas-ui/issues/35), nor measure the later
grouped-publication and range-policy changes delivered under [#42](https://github.com/ocarizr/atlas-ui/issues/42)
and [#46](https://github.com/ocarizr/atlas-ui/issues/46).

## Recorded metadata and admission cost

Measurements on 2026-12-04 used Windows x64, MSVC 19.44.35229.0 Release,
default AUTO job sanitizer disabled, 20 hardware threads, Intel Family 6 Model 198
Stepping 2. Affinity was not pinned. The comparison uses the same implementation
with accounting disabled/enabled; it is not a before/after comparison with an older
release. Values below are medians of 21 samples per configuration, including the
three recovery waves. No intrusive allocation census ran during those samples.

| Producers | Capacity | Attempts/s | P50 ns | P95 ns | P99 ns |
| --- | --- | --- | --- | --- | --- |
| 1 | 0 | 363236 | 1700 | 6500 | 20200 |
| 1 | 4096 | 356906 | 1700 | 7000 | 19900 |
| 1 | 1024 | 354007 | 1700 | 7300 | 21500 |
| 1 | 64 | 424122 | 2200 | 2500 | 4800 |
| 4 | 0 | 632841 | 1800 | 14600 | 79800 |
| 4 | 4096 | 615348 | 1900 | 16000 | 74200 |
| 4 | 1024 | 626261 | 1900 | 15600 | 81200 |
| 4 | 64 | 834828 | 4100 | 6100 | 10700 |

The unsaturated four-producer median throughput was 2.8% lower and P95 submission
latency 9.6% higher with accounting. Baseline sample throughput ranged from
434469 to 715934 attempts/s; enabled samples ranged from 404312 to 711160.
These overlapping, noisy ranges do not establish absence of regression or an
acceptable frame budget. The atomic reservation and bounded-mode cleanup lock
had measured cost in this historical comparison. The
[final revision report](job_scheduler_revision_measurements.md) measures the
current implementation against its preserved baseline and records the
acceptance decision; the figures here are not current-version timings.

| Capacity | Fill allocation requests | Fill requested bytes | Subsequent overload attempts | Overload allocation requests/bytes |
| --- | --- | --- | --- | --- |
| 64 | 768 | 111616 | 1024 | 0 / 0 |
| 1024 | 12288 | 1785856 | 1024 | 0 / 0 |

For these fixed empty tasks the entire fill requested 1744 bytes per task,
including transient preparation/queue storage. That cumulative fill count is an
upper bound on newly requested bytes still live from that fill, excluding
allocator overhead and the runtime/handle-array/TLS warmup. It is not a live-byte
measurement. Rejection did not create additional scheduler allocations in this
Release configuration. Every recovery wave released all record reservations;
peak records never exceeded capacity. Debug/ASan results are correctness evidence
and are deliberately excluded from this performance table.


## Publication storage

A request can return `job_errc::storage_exhausted` after reserving capacity when
a ready node, dependency link, parent edge or notification record cannot be
allocated. A rejected graph publishes no node. A range retains and joins its
fully prepared prefix. Payloads retire outside scheduler locks before their
reservation is released. This applies to the scheduler's checked publication
storage. It does not make arbitrary standard library or user allocations fallible.
