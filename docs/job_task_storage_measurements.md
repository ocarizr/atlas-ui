# Direct-task storage measurements

Historical report: mechanisms, timings and validation counts below describe the
recorded revisions, not necessarily the current implementation. See the
[final scheduler report](job_scheduler_revision_measurements.md) for the later
changes, measured gains, accepted limitations and completion of #34, #35, #39,
#42, #43 and #46. The original performance shortfalls remain documented.

This report supports [#42](https://github.com/ocarizr/atlas-ui/issues/42).
The implementation reduces ordinary-task metadata and specializes empty/single
dependency preparation. It preserves late completion registration and the
notification predicates/signals integrated by [#43](job_wakeup_measurements.md).
The [storage/probe guide](job_task_storage.md) defines the current mechanisms,
workload, intervals and XML schema.

## Earlier deliveries and scope at this revision

[#198](https://github.com/ocarizr/atlas-ui/pull/198) measured a bounded task/link
pool. Backing requests fell, but competing producers regressed and useful phased
work did not materially improve. The pool was rejected; its storage delivery
shipped the baseline probe and historical evidence. [#203](https://github.com/ocarizr/atlas-ui/pull/203)
compared benchmark-only static/cyclic/dynamic range runners. Fine-grain results
improved, but uneven coarse work regressed and runner diagnostics differed from
logical chunk diagnostics. It did not change production storage or scheduling.

This delivery implements compact direct-task storage and cheaper dependency
preparation. Bulk/range publication, compact internal chunk results and consumer
acceptance were outside this revision. Queue synchronization/wakeup work was
tracked under #43, grain/execution policy under #46 and consumer targets under #35.

## Method and provenance

Collected 2026-12-05 starting 17:33 UTC. Intel Core Ultra 7 265KF, 20 logical
threads, Windows x64 10.0.26300.0, Balanced power, no pinned affinity. MSVC
19.44.35229.0, CMake 3.31.6, Release `/O2 /Ob2 /DNDEBUG`, pinned manifest
dependencies, AUTO job checker disabled. No observer, native recorder or scheduler
profiler. Builds and tests were stopped during collection.

Baseline production revision: `2a63e39`, including the #43 wakeup changes.
An isolated checkout received only this delivery's benchmark sources and CMake
entry. Candidate production is retained in
`06284393bd6cb25eee6dd640314bd1a2074de079`.
Both used the same final probe, 128 bodies per producer, three warmups, 100
timing waves per case and one separate allocation census. Seven process pairs
alternated baseline-first/candidate-first order; all 24 cases retained raw XML
outside tracked source. Body results, callback counts and admitted-task totals
were checked after every wave. This is synthetic useful arithmetic, not a UI or
storage benchmark or a proof of consumer acceptance.

| Measured executable | SHA-256 |
| --- | --- |
| Baseline | `1a6a8bd7b6020136775072e3c3ad09448529c58d995013a6bdbdbcd731110389` |
| Candidate | `1d7163eca9d9a14415eaef22a432f5c0a12f262bd7c5a296b92d1bae99306f3f` |

Percentiles use nearest rank within each process. Displayed times are medians of
seven run percentiles in microseconds; ratios are medians of seven paired ratios
(candidate/baseline, lower is faster). A ratio of displayed median times may
differ from the paired ratio. Parentheses show the paired ratio's full range.
Samples are per batch, not per job. Callback cases include twice as many scheduler
tasks as roots/chains, so their total cost is not an isolated callback surcharge.

## Allocation requests and ownership

For one producer, all worker counts and useful-work settings had identical counts
across seven runs. Four producers multiply these totals by four.

| Topology | Requests before → after | Requested bytes before → after |
| --- | ---: | ---: |
| roots | 1536 → 1280 | 198656 → 173056 |
| chain | 2044 → 1534 | 216944 → 186264 |
| callbacks | 3584 → 2944 | 413696 → 362496 |

Roots remove two empty-index allocations per task (16.7% fewer requests) and
12.9% of requested bytes. Chains remove that empty-index cost for the first root and
four generic-preparation allocations for each of 127 links: 25.0% fewer requests,
14.1% fewer requested bytes. Sources with callbacks remove source-side empty-index
work and specialize notification dependencies; the optional delivery record adds
one allocation per notification. Net requests fall 17.9% and bytes 12.4%.

The intermediate metadata/single-dependency candidate, before bypassing the empty
index, left root request counts unchanged and saved only 48 requested bytes per
root. Roots still paid for constructing an empty `unordered_set` in the supported
MSVC STL. This is evidence of dependency-preparation cost in tasks without any
completion registration; callback support was not the entire overhead source.

A fresh-origin test also reproduced one eager mailbox-registry allocation before
its lazy-initialization correction; obtaining the final origin token allocates zero.
Origin and creator identities now copy scalars instead of retaining shared/weak
owners. Ordinary tasks never allocate the optional notification record. Late
registration creates a separate task; it does not retrofit source storage or
require an opt-in at source creation. Registration can still publish subscriber
links on unfinished sources. Successor/cycle nodes, payload binding,
queue entries, public result state and generic multi-prerequisite validation
still allocate. These request totals are not live bytes, retained memory or RSS;
first-thread token/mailbox startup is excluded by warmup. No pooling was added.

## End-to-end batch time

W/P denotes workers/producers. Rounds denotes arithmetic iterations per body.
All cases preserve output equivalence. P95/P99 columns are paired ratios, not
pooled percentiles.

| Topology | W/P | Rounds | P50 us before → after | P50 ratio (range) | P95 ratio | P99 ratio |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| roots | 1/1 | 0 | 255.3 → 241.5 | 0.928 (0.900–1.018) | 0.942 | 1.095 |
| chain | 1/1 | 0 | 276.1 → 276.4 | 1.008 (0.924–1.067) | 1.044 | 1.131 |
| callbacks | 1/1 | 0 | 532.1 → 514.3 | 0.962 (0.901–1.020) | 0.941 | 0.920 |
| roots | 1/1 | 128 | 254.4 → 238.7 | 0.901 (0.898–1.021) | 0.918 | 0.770 |
| chain | 1/1 | 128 | 270.9 → 269.3 | 0.974 (0.907–1.024) | 0.971 | 0.820 |
| callbacks | 1/1 | 128 | 525.8 → 502.6 | 0.954 (0.935–0.978) | 0.899 | 0.900 |
| roots | 1/4 | 0 | 911.7 → 832.6 | 0.918 (0.866–0.993) | 0.896 | 0.806 |
| chain | 1/4 | 0 | 902.0 → 887.2 | 0.988 (0.887–1.056) | 1.011 | 1.008 |
| callbacks | 1/4 | 0 | 1780.9 → 1752.8 | 0.979 (0.930–1.052) | 0.994 | 1.043 |
| roots | 1/4 | 128 | 1005.7 → 960.6 | 0.945 (0.861–0.989) | 0.971 | 0.994 |
| chain | 1/4 | 128 | 1006.8 → 1002.6 | 0.956 (0.858–1.179) | 0.976 | 0.892 |
| callbacks | 1/4 | 128 | 1824.9 → 1830.8 | 0.988 (0.910–1.112) | 1.003 | 0.999 |
| roots | 4/1 | 0 | 338.9 → 315.8 | 0.929 (0.841–0.994) | 0.943 | 0.949 |
| chain | 4/1 | 0 | 422.9 → 408.5 | 0.956 (0.864–1.006) | 0.913 | 1.012 |
| callbacks | 4/1 | 0 | 657.1 → 643.2 | 0.961 (0.932–1.048) | 0.907 | 0.960 |
| roots | 4/1 | 128 | 328.8 → 316.3 | 0.963 (0.780–1.066) | 0.948 | 0.865 |
| chain | 4/1 | 128 | 423.5 → 400.8 | 0.940 (0.836–1.024) | 0.924 | 0.948 |
| callbacks | 4/1 | 128 | 651.4 → 642.4 | 0.981 (0.926–1.052) | 0.995 | 0.923 |
| roots | 4/4 | 0 | 979.3 → 941.6 | 0.966 (0.872–1.033) | 0.942 | 0.868 |
| chain | 4/4 | 0 | 1101.8 → 1039.8 | 0.933 (0.900–1.076) | 0.928 | 0.928 |
| callbacks | 4/4 | 0 | 1963.8 → 1922.7 | 0.971 (0.908–1.002) | 0.974 | 0.884 |
| roots | 4/4 | 128 | 1010.8 → 986.4 | 0.981 (0.874–1.086) | 0.989 | 0.967 |
| chain | 4/4 | 128 | 1132.6 → 1072.8 | 0.959 (0.902–0.983) | 0.956 | 1.007 |
| callbacks | 4/4 | 128 | 1901.1 → 1893.0 | 0.989 (0.948–1.008) | 0.959 | 0.955 |

With four workers/four producers and 128 useful rounds, paired P50 ratios are
0.981 for roots, 0.959 for chains and 0.989 for callbacks. All seven chain P50
ratios were below one (0.902–0.983); root/callback ranges cross one.
This supports a local useful-work benefit for chains beyond allocation counts,
including competing producers. It does not establish
an improvement for every worker/workload combination.

One worker/one producer with zero arithmetic rounds regressed for chains:
P50 1.008, P95 1.044 and P99 1.131 (0.597–1.348). Zero-round roots on that
topology had P99 1.095 (0.858–1.234). Useful chains on four workers/four
producers had P99 1.007 (0.884–1.145), despite their improved P50.
These regressions and broad ranges remain visible; lower allocation counts do
not establish better tails. No universal timing budget or
claim of eliminated contention is inferred from these unpinned local runs.

## Producer batch submission

Submission includes registration in callback cases and excludes producer waits.
It overlaps execution, so it is not a decomposition to subtract from elapsed time.

| Topology | W/P | Rounds | P50 us before → after | P50 ratio (range) | P95 ratio | P99 ratio |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| roots | 1/1 | 0 | 208.0 → 189.8 | 0.913 (0.887–1.006) | 0.921 | 1.026 |
| chain | 1/1 | 0 | 226.2 → 224.4 | 1.006 (0.918–1.050) | 1.066 | 1.095 |
| callbacks | 1/1 | 0 | 386.0 → 360.3 | 0.954 (0.893–0.969) | 0.949 | 0.893 |
| roots | 1/1 | 128 | 211.8 → 195.8 | 0.912 (0.844–1.030) | 0.942 | 0.701 |
| chain | 1/1 | 128 | 230.0 → 229.7 | 0.990 (0.902–1.044) | 0.957 | 0.837 |
| callbacks | 1/1 | 128 | 382.4 → 362.9 | 0.941 (0.906–0.980) | 0.878 | 0.880 |
| roots | 1/4 | 0 | 570.2 → 516.8 | 0.907 (0.854–1.071) | 0.892 | 0.865 |
| chain | 1/4 | 0 | 705.6 → 700.5 | 0.972 (0.926–1.089) | 0.983 | 1.023 |
| callbacks | 1/4 | 0 | 1190.3 → 1157.8 | 0.957 (0.879–1.064) | 0.970 | 0.996 |
| roots | 1/4 | 128 | 481.6 → 428.8 | 0.911 (0.876–1.005) | 0.922 | 0.930 |
| chain | 1/4 | 128 | 649.2 → 604.2 | 1.008 (0.881–1.065) | 0.931 | 1.021 |
| callbacks | 1/4 | 128 | 1113.5 → 1006.9 | 0.920 (0.832–1.117) | 0.959 | 1.061 |
| roots | 4/1 | 0 | 294.4 → 273.2 | 0.906 (0.815–0.988) | 0.937 | 0.938 |
| chain | 4/1 | 0 | 382.2 → 368.5 | 0.940 (0.850–0.991) | 0.922 | 0.966 |
| callbacks | 4/1 | 0 | 544.0 → 527.7 | 0.949 (0.925–1.058) | 0.939 | 0.905 |
| roots | 4/1 | 128 | 286.0 → 266.9 | 0.934 (0.756–1.057) | 0.939 | 0.900 |
| chain | 4/1 | 128 | 384.7 → 357.6 | 0.948 (0.841–1.019) | 0.929 | 0.955 |
| callbacks | 4/1 | 128 | 542.2 → 527.9 | 0.974 (0.923–1.040) | 0.972 | 0.929 |
| roots | 4/4 | 0 | 806.8 → 737.5 | 0.914 (0.829–1.092) | 0.948 | 0.902 |
| chain | 4/4 | 0 | 974.3 → 896.9 | 0.921 (0.855–1.070) | 0.919 | 0.911 |
| callbacks | 4/4 | 0 | 1654.0 → 1608.7 | 0.951 (0.890–0.994) | 0.965 | 0.912 |
| roots | 4/4 | 128 | 782.0 → 758.9 | 0.944 (0.886–1.144) | 0.980 | 1.043 |
| chain | 4/4 | 128 | 944.4 → 884.1 | 0.936 (0.873–0.987) | 0.922 | 1.008 |
| callbacks | 4/4 | 128 | 1554.1 → 1580.4 | 0.998 (0.926–1.017) | 0.977 | 0.942 |

Four workers/four producers with useful bodies had submission P50 ratios of
0.944 / 0.936 / 0.998 for roots / chains / callbacks. This probe observes batch
producer latency, not individual API-call percentiles. Histograms from #39 remain
the separate intrusive attribution tool; none were enabled in these timings.

## Validation and limits

Test-first checks failed on retained 16-byte thread/creator owners and dynamically
allocated single-predecessor storage before implementation. A further allocation
test reproduced the empty-index cost before its early-return correction.
Native tests cover zero-allocation fresh origin identity, optional delivery state,
unique/exhausted thread tokens, late registration on successful/failed/cancelled
sources, callbacks on callbacks, post-teardown handles and rejected foreign
dependencies. Existing tests retain
cycle rejection, joins, cancellation, failure selection, trace/observer affinity
and cleanup coverage. Origin-thread allocation faults cover 40 boundaries for
both single-dependency admission and notification registration, with reservation
rollback, forbidden execution and reentrant payload destruction checks.

Checked MSVC STL allocates debug iterator proxies in some `noexcept` constructors;
injecting failure there terminates instead of throwing through admission. The
fault matrix therefore skips checked-STL builds and is validated in Release and
Release ASan. Debug ASan separately validates ordinary behavior and lifetimes.
The injector covers ordinary origin-side new, not worker/DLL/malloc/OS failures.
ASan, controlled concurrency and analysis do not substitute for native race detection.

Release, MSVC analysis and clang-cl/clang-tidy each passed 349 native checks
(323 jobs, eight benchmark and 18 diagnostics checks). Release ASan with the
declared-access checker passed 350 checks, including all 80 fault boundaries.
Debug ASan passed 270 checks and skipped those 80 checked-STL fault cases.
Affected UI/streaming/renderer-jobs consumers passed 588 checks; one external-link
streaming case was skipped because file-symlink creation was unavailable.
Selected pytest schema/report/impact checks passed 33 cases with the native binary
explicitly selected. Repository and pinned formatting/documentation checks passed.
Seeded Release stress repeated 92 callback/cycle/dependency/wakeup/join tests 30
times (2,760 executions) and all 82 storage/fault tests ten times (820 executions),
with shuffle seed 4205; every execution passed.

The workload does not establish consumer-specific budgets, full-frame/streaming
throughput or minimum profitable grain size. These measurements alone did not
satisfy the original #35/#42/#43 performance targets. Later storage/publication
changes and the final acceptance decision are recorded in the final report.
