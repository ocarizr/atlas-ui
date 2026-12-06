# Causal profiling and instrumentation measurements

Historical report: mechanisms, timings and validation counts below describe the
recorded revisions, not necessarily the current implementation. See the
[final scheduler report](job_scheduler_revision_measurements.md) for the later
changes, measured gains, accepted limitations and completion of #34, #35, #39,
#42, #43 and #46. The original performance shortfalls remain documented.

## Method and provenance

Collected on 2026-12-04: Intel Core Ultra 7 265KF, 20 logical threads,
68,403,589,120 bytes RAM, Windows x64 10.0.26300.0, Balanced power, no pinned
affinity. Builds and tests were stopped during timing. Toolchain: MSVC
19.44.35229.0, CMake 3.31.6, Release, pinned manifest dependencies.

Reference production source: `d1d199c609108bded2cb309ae98bcd42dc7276f5`.
Both implementations used this change's benchmark sources. The isolated reference
received only that benchmark directory, its CMake entry and the data-only scheduler
report header, with `ATLAS_OVERHEAD_BASELINE=ON`. No candidate production source was
substituted. The candidate is the implementation accompanying this report.

The [probe guide](job_profiling.md#reproducible-probes) defines intervals and
exclusions. Each case has three warmups and 100 measured batches. Seven alternating
executable pairs retain all samples. P50/P95/P99 use nearest rank within each run;
reported ratios are medians of seven paired ratios, with minimum/maximum ranges.
Default comparison: profiling compiled in, jobs checker out. Policy comparisons
change exactly one flag. These are local observations, not portable thresholds.

The comparison tool retains raw XML, UTC collection time, build provenance and
binary hashes in the caller's output directory. Generated reports and executables
are not repository assets. The implementation comparison began at 20:29 UTC.

## Before/after batch timing

Four workers, four producers, 256 tasks/batch, zero arithmetic rounds. Ratios are
candidate/reference; below 1 is faster. Parentheses show the paired P50 range.
Each percentile column is computed independently, not from pooled samples.

| Mode | P50 ratio (range) | P95 ratio | P99 ratio |
| --- | --- | --- | --- |
| No observer | 1.024 (0.999–1.085) | 1.036 | 0.993 |
| No-op observer | 1.008 (0.917–1.074) | 0.973 | 1.098 |
| Runtime-disabled capture | 0.956 (0.898–1.016) | 1.046 | 1.046 |
| Filtered logging | 0.987 (0.932–1.042) | 0.991 | 0.990 |
| Synchronous logging | 1.019 (1.004–1.069) | 1.045 | 0.942 |
| Asynchronous logging | 1.043 (0.943–1.080) | 0.993 | 1.028 |
| Complete capture | 0.982 (0.915–1.053) | 0.977 | 0.973 |
| Saturated capture | 1.026 (0.927–1.117) | 1.083 | 0.955 |
| Native recording | 1.070 (1.013–1.110) | 1.054 | 1.113 |

Median run P50 values in microseconds were 466.3 → 476.8 for no observer,
510.5 → 484.2 for disabled capture, and 509.1 → 537.4 for native recording.
Ratios of those separate medians can differ from median paired ratios.
With 128 useful rounds, no-observer P50 was 476.2 → 482.2 microseconds, paired ratio
1.002 (0.989–1.053), P95 1.019 and P99 1.105. The one-worker/one-producer empty
case had P50 ratio 0.972 (0.870–1.058).

This does not establish a scheduler throughput improvement. Ordinary/enabled modes
have mixed changes and noisy tails: the selected empty case's seven P99 ratios
span 0.535–1.885. Native recording regressed consistently at P50 in this case.
Its enabled cost is the tradeoff for smaller ordinary task state.

## Allocation requests and scopes

Separate censuses over 64 operations produced identical totals across seven runs.
These are replacement-new requests, not live memory or RSS.

| Isolated path | Calls, before = after | Requested bytes, before → after |
| --- | --- | --- |
| Payload binding | 64 | 2,048 → 2,048 |
| Context-only root | 704 | 109,056 → 96,256 |
| One terminal prerequisite | 960 | 118,272 → 105,472 |
| 64-prerequisite fan-in | 13,824 | 989,696 → 976,896 |

Moving optional metadata out of every task saves 200 requested bytes/task without
reducing calls. In the 256-task empty batch, requests fell 448,512 → 397,312 bytes
(11.4%), at 3,072 calls. Enabled native recording instead rose to 3,328 calls and
452,608 bytes: one extra 216-byte allocation/task, net +16 bytes/task over reference.
Its reserved 26,624-record vector grew 5,324,800 → 5,750,784 bytes for readiness/body
metadata; labels/edges are extra. Scheduler histogram/counter storage was 5,400
bytes per enabled runtime, excluding inline pool fields and allocator overhead.

Each scope run has 21 alternating samples/policy, each processing 10,000 long-label
scopes. Times are medians of seven run medians; ratios are paired run-median ratios.
Calls/bytes come from separate 10,000-scope censuses.

| Scope | Microseconds, before → after | Ratio (range) | Calls / requested bytes, before → after |
| --- | --- | --- | --- |
| Owned, disabled | 897.6 → 23.2 | 0.026 (0.021–0.026) | 20,000 / 1,280,000 → 0 / 0 |
| Owned, enabled | 2,442.2 → 2,397.1 | 0.991 (0.967–0.999) | 40,001 / 2,560,048 → unchanged |
| Borrowed, disabled | 503.5 → 7.9 | 0.016 (0.016–0.016) | 0 / 0 → unchanged |
| Borrowed, enabled | 1,989.5 → 1,962.5 | 1.003 (0.971–1.020) | 20,001 / 1,280,048 → unchanged |

Disabled owned labels are no longer constructed; disabled capture skips its
recording mutex. Borrowed scopes skip optional clocks and unwind queries. Enabled
capture/error accounting remains intact. Debug/ASan checks also require zero
disabled allocations, including checked-STL string proxy storage.

## Instrumentation perturbation and attribution

Within candidate runs, the selected empty case had median P50 ratios relative to
no observer of 1.026 for a no-op observer, 0.999 for disabled capture, 0.989 for
filtered logging, 1.167/1.197 for synchronous/asynchronous logging, 1.140/1.099 for
complete/saturated capture and 1.122 for native recording. Logging uses an in-memory
sink; asynchronous elapsed includes flush. These costs exclude physical storage
and are not additive components.

Scheduler attribution was especially intrusive: P50 ratio 1.808 (1.684–1.866),
P95 1.591 and P99 1.433. With 128 rounds its P50 ratio was 1.875. Primary
no-observer timing enables neither histograms nor native recording. Reference
compatibility mode has no scheduler profiler and is not a valid attribution-cost
baseline.

The first candidate empty-case attribution run observed these histogram intervals
in nanoseconds, including warmup, samples, census and shutdown:

| Observation | Count | P50 bucket | P95 bucket |
| --- | --- | --- | --- |
| Mutex acquisition | 110,106 | 64–127 | 16,384–32,767 |
| Initial `try_lock` failed | 36,261 | 4,096–8,191 | 32,768–65,535 |
| Mutex hold | 110,106 | 128–255 | 256–511 |
| Task preparation | 26,624 | 256–511 | 1,024–2,047 |
| Prerequisite preparation | 26,624 | 64–127 | 512–1,023 |
| Admission validation | 26,624 | 0–1 | 64–127 |
| Ready publication | 26,624 | 64–127 | 128–255 |
| Queue selection | 26,624 | 128–255 | 256–511 |
| Completion | 26,624 | 64–127 | 256–511 |

Independent roots produce no parent joins; controlled tests exercise that metric.
Nested stages must not be summed, zero-resolution buckets are not free operations,
and failed `try_lock` observations are only a contention proxy.

That run issued 53,248 `notify_all` calls, observed 1,496 initially ineligible waits
and 2,795 post-wait checks, 1,303 empty. These are API/predicate observations, not OS
wake counts. A separate native run distributed 26,624 bodies across workers as
6,702 / 7,043 / 6,150 / 6,729; callback wall totals were 12.50 / 13.07 / 12.29 /
14.01 ms. These help distinguish imbalance from waiting without claiming CPU
utilization. Queue/notification changes still require representative consumer
evidence and preserved waiter semantics.

Complete capture retained 512 events and 12,032 string bytes without loss.
Saturation retained eight events and 188 string bytes, explicitly reporting 504
drops. Thread-track admission caused small saturated census allocation variation.
Saturation is incomplete evidence, never a substitute for complete capture.

## Build-policy comparisons

Separate seven-pair runs hold all other provenance constant. For four workers,
four producers and zero rounds, P50 ratios are policy-on/policy-off:

| Policy and case | P50 ratio (range) |
| --- | --- |
| Compiled profiling, no destination | 0.975 (0.920–1.122) |
| Compiled profiling, runtime-disabled capture | 0.994 (0.921–1.045) |
| Compiled profiling, complete capture | 1.082 (1.011–1.265) |
| Compiled profiling, saturated capture | 1.063 (0.960–1.163) |
| Jobs checker, declared disjoint write access | 1.028 (0.931–1.096) |

No-destination ratios span 1 and do not establish a benefit from compiling probes
in. Checker P95/P99 ratios were 1.017/1.137; this measures declared-access checking,
not ASan or a native race detector. ASan is validated separately for correctness.
Mandatory public task clocks, labels and statistics remain in both policies.

Executable SHA-256 values identify the retained measurement inputs:

| Input | SHA-256 |
| --- | --- |
| Reference | `d4ca443eb944c41db5c7e3bd266fe724da1cf9d49f01a367ea899e3f4b77b50c` |
| Candidate, profiling on / checker off | `34349e6e169bf5a1447ef2f11442ce8032c5b0bb376e8f38a4c17a881454d480` |
| Candidate, profiling off | `6864c76331b6663c4e86ee3543e01d4340dde4551711123fc2ff172ea9755e93` |
| Candidate, checker on | `98784e66d63cf250894a8dbafb763686add5538845430acd38a89c301d5f4c27` |

## Acceptance limits

The synthetic workload checks output equivalence, capture loss, scheduler stages
and disabled allocation invariants. It does not measure full UI frames, storage
latency, process RSS or an exact scheduler critical path. The known trace imports
two runtime namespaces, chains, fan-in and descendant joins into Perfetto v59.1,
requiring all ten flows and zero importer errors.

Consumer acceptance remains tied to [#35](https://github.com/ocarizr/atlas-ui/issues/35).
This report supports [#39](https://github.com/ocarizr/atlas-ui/issues/39); it does not
invent consumer budgets or mark that performance acceptance complete.
