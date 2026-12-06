# Job metadata, waits and ready-range publication

This report follows the completion-wait baseline in
[the preceding comparison](job_completion_measurements.md) and supports #34,
#35, #39, #42, #43 and #46. Changes are confined to jobs orchestration, diagnostic
probes, tests and contracts. UI/renderer/streamer bodies, workload seeds, output
checks, primary benchmark algorithms and execution-policy overrides are unchanged.

The original shared performance targets remain **unmet**. Four-worker/four-producer roots
meet the selected 10% P50/P95 improvement goals and every admission comparison
meets its recorded regression budget. Two chain configurations exceed their
budgets; all four consumer policy-goal groups remain unmet.

On 2026-12-06, the project owner explicitly accepted the measured gains as
sufficient to complete #34, #35, #39, #42, #43 and #46 and ended this optimization
effort after three reviews. This decision supersedes the original requirement
to keep those issues open until every relative performance target passes.
Correctness, ownership, capacity and cleanup requirements remain in force;
the documented chain regressions and unmet consumer targets are accepted
limitations. No further optimization or benchmark cycle is required for these
issues. Further optimization was deprioritized because its expected benefit
did not justify further investigation cost. PR integration remains a separate
review/CI step.

## Scope and recorded limits

The baseline is `8685c3f659b1691bb2529a94b83cd4295639904a`. Before revision-one
timing began, additional local review limits were recorded at 2026-12-06
04:23:31 UTC, alongside the unchanged
[consumer goals](job_consumer_acceptance.md#pre-comparison-scope-and-targets):

| Observation | Local review limit |
| --- | --- |
| Roots, four workers/four producers, zero and 128 rounds | P50 and P95 candidate/reference at most 0.90 |
| Other task-wave regression budgets | P50/P95 at most 1.05, P99 at most 1.10 |
| Admission, comparing the same capacity/producer configuration | Throughput at least 0.95; P50/P95 at most 1.05; P99 at most 1.10 |
| Useful-work crossover | Lower the profitable useful-work cost by a measured sweep step for regular and uneven multiworker ranges, retaining actual chunk execution |
| Fixed-label bounded metadata | No peak/retained-byte growth; zero task bytes after complete retirement |

These were workload-specific review goals, not universal scheduler deadlines.
The original UI single-task/chunks and native chunks/single-task improvement
goals were evaluated independently. A fallback-only win, fewer allocations,
or a successful correctness suite does not establish that those goals passed.
Their unmet results are accepted under the decision above.
The first memory census is exploratory; its observed percentage reductions
were not independently selected as percentage targets beforehand.

## Three revisions

1. Replace empty subscriber/cycle `std::list` heads with owned populated chains.
   Ready workers bypass stop-token wait registration when eligible work exists.
2. Replace unrelated task-completion broadcasts with stack-owned per-task wait
   registrations and targeted mailbox delivery. Ordinary waits avoid the
   auxiliary heap mutex used by the measured condition adapter. Pending waits
   retain task ownership across callbacks that reset the original handle.
3. Remove ready-queue heap sentinels while retaining FIFO/weighted selection and
   arbitrary graph-node transfer in O(1). Keep direct-task capacity ownership
   inline in its existing cycle marker. Extend eligible trivial binding to five
   pointer words, remove duplicate range-root labels and publish ready chunks
   in stack groups of at most eight under one commit lock.

All groups retain separate logical tasks, maximum callback spans, original
indexed labels, options, access guards, cancellation, failure precedence and
joins. Preparation and user cleanup remain outside scheduler locks. Later
preparation/identity failure commits the earlier valid prefix and releases
rejected storage. No global task pool, work-claiming runner, ISA requirement or
client-body arithmetic optimization was introduced. The measured hot stages
were allocation/preparation, mutex contention and coordination; SIMD arithmetic
inside clients would be a different optimization scope.

Controlled tests first exposed the old allocations, 17 publication lock
acquisitions for 17 chunks, unrelated completion broadcast and a reentrant
pending-wait access violation. The final controlled range test observes three
publication acquisitions. Queue tests retain stable addresses through arbitrary
transfers and iterative deep teardown. Allocation fault tests cover every
preparation boundary for trivial and potentially throwing-copy callables,
including group boundaries, capacity recovery and joined partial writes.

The third review also found a preparation-failure lifetime defect in its first
candidate: a local reservation could unwind before a partially prepared task's
payload was destroyed. A reentrant destructor observed one charged record where
the parent plus failed child required three. The correction transfers the charge
into any already created cycle marker before unwinding. The test now observes
three during cleanup, one after rejection and zero after releasing the root.
The first third-revision binaries and all three process pairs are retained as
superseded evidence. The final tables use a complete new three-pair collection
of the corrected source, regardless of whether its timing is better or worse.

## Collection and provenance

Core Ultra 7 265KF, 20 logical processors, RTX 5070 Ti, Windows x64
10.0.26300, Balanced power, no pinned affinity. MSVC 19.44.35229.0,
CMake 3.31.6, Release and the existing pinned dependencies. Primary timings
disable access checking, native capture and compiled profiler probes.
Revision one began 04:24:25 UTC, revision two 10:55:47 UTC and revision three
11:47:29 UTC on 2026-12-06; the corrected third-revision retest began at
12:32:19 UTC. Each collection preserves all three process pairs in
reference/candidate, candidate/reference, reference/candidate order. Builds,
tests and dependency preparation were stopped before each timing collection.

Each task-wave case retains 100 samples after three warmups; each full range
study covers 132 cases, seven strategies and 100 samples per strategy/case,
with persistent warmed workers and producers. Raw samples preserve producer
submission and whole-wave elapsed intervals separately. Admission covers
capacities zero/4,096/1,024/64 and one/four persistent producers, including
near-capacity rejection and three recovery waves. Its report retains 21
per-wave summaries per configuration; the admission table uses each process's
median reported per-wave percentile and harmonic attempt rate. It is not a
pooled percentile over unavailable individual attempts.

UI retains 100 frames per scenario/policy after five warmups, with one/four
workers and quiet/competing-load modes. Native D3D12 WARP uses 100 CPU submission
samples after three warmups over all draw/pass/worker/policy combinations.
Exact output and native readback are checked outside timing; GPU waits/readback
are untimed. Load is the unchanged warm-file external streamer producer plus
urgent ready CPU arrivals. Each scenario joins the producer and drains output
residency to zero. These are CPU orchestration/frame/submission intervals, not
presentation latency or sustained cold-storage/GPU throughput.

Ratios pair run-level nearest-rank percentiles before taking their median;
ranges retain the minimum/maximum paired ratio. Samples/processes are never
pooled or discarded. P99 has limited resolution with 100 samples; scheduler,
OS/core and driver variation remains uncontrolled. Synthetic zero-round jobs
still bind data, declare access and write verified output.

| Primary executable | Baseline SHA-256 | Final candidate SHA-256 |
| --- | --- | --- |
| Jobs | `3d8a06b098c3eed284ed344415f07c22c7e3d7f106a924e4dd8997977512b001` | `cfdc8e65211dbe9471555262071ae5e086722b9bf541e80b5c45656a56008421` |
| UI | `41d29b6f59509f452323b9ee472c49320add937eaf08e33bf180103726e90bc5` | `09e9026f730e53a69467777d503b38ea52b0dc0140dd10a6fea0e8fd8f945f3b` |
| Native renderer | `60650b5000e7af10556708b337a364ebe18bc06edab4f0076e4f6863b4550df8` | `690ca78c12cf948a09abf8ad8c61b3628137800a8d1fe73ce7d997bdc971d919` |

The final 42-file code/CI source manifest SHA-256, recorded before collection,
is `ac00cd1eb9f6723b32cf302887f2afc4b07bf005912d2e1af7515bc234c58349`.
Only report text was edited after this final snapshot; the measured code is unchanged.
Intermediate patches, new private headers, executable hashes and raw XML/text
remain in excluded local measurement storage. The final source is delivered
with this report; generated measurements are not repository fixtures.

## Fixed-label requested memory

The dedicated replacement-new observer is separate from every primary timing
executable. The same final observer source was also linked to the preserved
baseline jobs library using its matching archived public headers. All 12
capacity/worker/recovery combinations reject
1,024 excess roots, admit no rejected body, retain no extra rejection storage
and drain to zero live task bytes and zero charged records. The fixed pool
generation also reaches zero on teardown.

| Per accepted root, accounting enabled | Baseline | Revision one | Revision two | Final |
| --- | ---: | ---: | ---: | ---: |
| Allocation calls | 7 | 5 | 5 | 3 |
| Requested/peak filled bytes | 1,168 | 1,064 | 1,072 | 864 |
| Terminal retained bytes | 1,000 | 896 | 904 | 696 |
| Task bytes after full retirement | 0 | 0 | 0 | 0 |

For capacity 64, peak task bytes fall from 74,752 to 55,296 and terminal
retained bytes from 64,000 to 44,544. Capacity 1,024 scales these fixed roots
linearly. One-worker fixed live pool storage falls from 3,201 to 1,785 bytes.
The final root reductions are 57.1% fewer calls, 26.0% fewer peak requested bytes
and 30.4% fewer retained bytes on this toolchain. The per-waiter pointer adds
eight task bytes in revision two; it is included, not hidden, in these totals.

Counts exclude observer headers/alignment padding, allocator overhead,
CRT/DLL/native allocations and RSS. Host result slots precede the task census.
Labels and borrowed payloads are fixed; record admission does not impose a
universal byte cap on arbitrary owned inputs/labels. Checked-STL runs report
transient pre-admission string proxies separately and still require zero live
rejection bytes. Unchecked Release requires zero rejection calls/bytes.

## Final uninstrumented task waves

Each latency cell is P50/P95/P99 in microseconds. Paired ratios retain median (minimum-maximum). Throughput compares identical logical work per wave; it is not compared across topologies.

| Topology W/P/R | Elapsed us baseline → final | Elapsed P50 / P95 / P99 ratio | Submission P50 / P95 / P99 ratio | Throughput ratio |
| --- | --- | --- | --- | --- |
| roots 1/1/0 | 213.4/242.5/270.8 → 148.3/181.2/229.9 | 0.695 (0.679-0.770) / 0.731 (0.725-0.840) / 0.849 (0.599-0.924) | 0.686 (0.653-0.763) / 0.746 (0.697-0.798) / 0.744 (0.643-0.781) | 1.432 (1.278-1.449) |
| chain 1/1/0 | 236.4/276.1/362.6 → 205.2/235.7/302.2 | 0.868 (0.829-0.876) / 0.880 (0.841-0.902) / 0.907 (0.710-1.081) | 0.878 (0.825-0.891) / 0.892 (0.869-0.893) / 0.909 (0.742-0.944) | 1.149 (1.147-1.190) |
| callbacks 1/1/0 | 454.5/558.7/648.2 → 356.9/417.4/473.1 | 0.785 (0.737-0.819) / 0.738 (0.729-0.864) / 0.813 (0.592-0.837) | 0.792 (0.774-0.849) / 0.796 (0.739-0.895) / 0.784 (0.619-0.882) | 1.292 (1.201-1.364) |
| roots 1/1/128 | 198.9/247.8/278.6 → 146.3/174.6/205.3 | 0.737 (0.734-0.795) / 0.723 (0.668-0.778) / 0.746 (0.570-0.799) | 0.738 (0.705-0.781) / 0.774 (0.653-0.801) / 0.724 (0.607-0.749) | 1.345 (1.281-1.410) |
| chain 1/1/128 | 257.0/319.6/468.4 → 195.4/216.6/243.5 | 0.771 (0.705-0.773) / 0.735 (0.611-0.782) / 0.597 (0.480-0.613) | 0.753 (0.722-0.805) / 0.733 (0.709-0.789) / 0.603 (0.563-0.752) | 1.330 (1.320-1.472) |
| callbacks 1/1/128 | 476.5/551.3/630.5 → 370.8/437.1/500.3 | 0.779 (0.778-0.806) / 0.791 (0.754-0.827) / 0.791 (0.763-0.809) | 0.801 (0.786-0.817) / 0.752 (0.725-0.825) / 0.733 (0.721-0.799) | 1.273 (1.236-1.287) |
| roots 1/4/0 | 793.3/935.5/1155.4 → 632.2/760.6/870.8 | 0.797 (0.781-0.828) / 0.806 (0.769-0.816) / 0.767 (0.730-0.780) | 0.685 (0.632-0.686) / 0.725 (0.715-0.775) / 0.839 (0.755-0.842) | 1.248 (1.220-1.277) |
| chain 1/4/0 | 868.2/977.7/1172.6 → 731.3/962.0/1380.3 | 0.844 (0.821-0.867) / 0.983 (0.979-0.984) / 1.069 (0.950-1.200) | 0.786 (0.745-0.836) / 0.820 (0.722-0.887) / 0.819 (0.554-0.983) | 1.145 (1.139-1.163) |
| callbacks 1/4/0 | 1714.2/1896.5/1998.4 → 1529.5/1756.4/1817.5 | 0.887 (0.836-0.925) / 0.926 (0.858-0.953) / 0.909 (0.871-0.967) | 0.852 (0.807-0.905) / 0.887 (0.857-0.967) / 0.930 (0.912-1.021) | 1.139 (1.076-1.169) |
| roots 1/4/128 | 812.3/942.3/1053.4 → 680.6/791.9/869.0 | 0.831 (0.823-0.838) / 0.800 (0.795-0.840) / 0.825 (0.678-0.985) | 0.634 (0.574-0.655) / 0.693 (0.621-0.741) / 0.714 (0.655-0.758) | 1.191 (1.180-1.230) |
| chain 1/4/128 | 889.9/1035.2/1074.6 → 944.7/1109.1/1208.8 | 1.117 (0.974-1.136) / 1.071 (1.037-1.075) / 1.125 (1.107-1.133) | 0.540 (0.538-0.557) / 0.712 (0.703-0.744) / 0.774 (0.748-0.829) | 0.910 (0.900-1.034) |
| callbacks 1/4/128 | 1688.4/1887.3/2045.9 → 1409.8/1657.0/2272.5 | 0.878 (0.835-0.879) / 0.910 (0.840-0.982) / 1.085 (0.821-1.253) | 0.792 (0.770-0.883) / 0.909 (0.819-0.910) / 1.069 (0.838-1.319) | 1.118 (1.098-1.197) |
| roots 4/1/0 | 284.9/338.0/373.8 → 237.6/292.8/314.2 | 0.812 (0.780-0.857) / 0.838 (0.812-0.880) / 0.813 (0.792-0.841) | 0.842 (0.765-0.859) / 0.835 (0.784-0.858) / 0.719 (0.706-0.870) | 1.220 (1.171-1.267) |
| chain 4/1/0 | 367.9/442.5/506.4 → 314.1/366.8/393.4 | 0.843 (0.761-0.855) / 0.809 (0.755-0.832) / 0.673 (0.662-0.828) | 0.839 (0.753-0.840) / 0.822 (0.760-0.838) / 0.659 (0.552-0.810) | 1.195 (1.168-1.292) |
| callbacks 4/1/0 | 599.4/660.8/706.4 → 513.6/568.2/656.2 | 0.841 (0.827-0.868) / 0.851 (0.850-0.891) / 0.866 (0.833-1.071) | 0.851 (0.830-0.868) / 0.873 (0.827-0.878) / 0.891 (0.840-1.028) | 1.192 (1.155-1.203) |
| roots 4/1/128 | 271.2/313.5/329.5 → 236.8/275.6/287.8 | 0.881 (0.767-0.898) / 0.879 (0.784-0.914) / 0.871 (0.856-0.924) | 0.879 (0.751-0.883) / 0.848 (0.778-0.900) / 0.849 (0.844-0.953) | 1.144 (1.113-1.262) |
| chain 4/1/128 | 374.6/435.5/511.4 → 306.3/368.8/441.1 | 0.808 (0.800-0.845) / 0.855 (0.802-0.869) / 0.862 (0.752-0.994) | 0.804 (0.782-0.838) / 0.812 (0.795-0.871) / 0.879 (0.754-0.928) | 1.215 (1.175-1.247) |
| callbacks 4/1/128 | 600.6/661.3/782.9 → 515.8/562.9/615.2 | 0.855 (0.843-0.859) / 0.855 (0.851-0.856) / 0.786 (0.701-0.905) | 0.865 (0.835-0.866) / 0.859 (0.859-0.869) / 0.798 (0.641-0.857) | 1.188 (1.178-1.191) |
| roots 4/4/0 | 859.7/1043.6/1259.8 → 691.9/815.5/961.6 | 0.817 (0.772-0.822) / 0.779 (0.739-0.816) / 0.763 (0.723-0.832) | 0.820 (0.761-0.839) / 0.827 (0.766-0.834) / 0.802 (0.761-0.807) | 1.230 (1.212-1.287) |
| chain 4/4/0 | 1038.7/1328.8/1488.9 → 899.3/1051.9/1200.2 | 0.874 (0.806-0.885) / 0.792 (0.735-0.822) / 0.806 (0.769-0.837) | 0.852 (0.771-0.867) / 0.788 (0.701-0.819) / 0.740 (0.706-0.907) | 1.169 (1.163-1.246) |
| callbacks 4/4/0 | 1860.4/2084.9/2172.8 → 1525.8/1699.4/1748.1 | 0.825 (0.791-0.869) / 0.827 (0.774-0.862) / 0.801 (0.751-1.126) | 0.824 (0.776-0.877) / 0.824 (0.792-0.883) / 0.796 (0.754-0.993) | 1.231 (1.145-1.270) |
| roots 4/4/128 | 850.3/966.8/1071.9 → 730.4/800.8/894.8 | 0.859 (0.803-0.860) / 0.835 (0.794-0.839) / 0.822 (0.798-0.883) | 0.772 (0.765-0.839) / 0.842 (0.838-0.865) / 0.847 (0.757-0.884) | 1.174 (1.161-1.230) |
| chain 4/4/128 | 1036.3/1185.0/1221.1 → 870.4/1036.5/1415.6 | 0.840 (0.795-0.885) / 0.905 (0.733-0.906) / 1.201 (0.636-1.277) | 0.830 (0.778-0.831) / 0.882 (0.725-0.916) / 1.037 (0.719-1.237) | 1.158 (1.112-1.284) |
| callbacks 4/4/128 | 1850.5/2114.0/2391.1 → 1579.3/1798.0/1986.3 | 0.871 (0.823-0.872) / 0.829 (0.794-0.890) / 0.882 (0.723-0.889) | 0.876 (0.829-0.897) / 0.895 (0.813-0.901) / 0.850 (0.745-0.974) | 1.143 (1.140-1.227) |

Task-wave median regression-limit exceedances: chain|1|4|128 P50=1.117; chain|1|4|128 P95=1.071; chain|1|4|128 P99=1.125; chain|4|4|128 P99=1.201.

## Final admission comparison

| Capacity / producers | P50 / P95 / P99 ratio | Attempt-throughput ratio |
| --- | --- | --- |
| 0 / 1 | 0.600 (0.533-0.625) / 0.887 (0.875-0.925) / 0.863 (0.769-0.926) | 1.247 (1.225-1.306) |
| 4096 / 1 | 0.625 (0.562-0.688) / 0.889 (0.879-0.909) / 0.935 (0.870-0.951) | 1.292 (1.250-1.303) |
| 1024 / 1 | 0.625 (0.562-0.688) / 0.893 (0.868-0.893) / 0.862 (0.823-0.870) | 1.295 (1.230-1.322) |
| 64 / 1 | 1.000 (1.000-1.000) / 1.000 (1.000-1.000) / 0.927 (0.900-0.973) | 1.017 (1.017-1.032) |
| 0 / 4 | 0.643 (0.625-0.667) / 0.775 (0.723-0.881) / 0.770 (0.618-0.895) | 1.174 (1.159-1.254) |
| 4096 / 4 | 0.643 (0.625-0.733) / 0.809 (0.804-0.833) / 0.644 (0.641-0.841) | 1.205 (1.169-1.205) |
| 1024 / 4 | 0.667 (0.600-0.688) / 0.852 (0.841-0.871) / 0.904 (0.853-0.945) | 1.177 (1.129-1.267) |
| 64 / 4 | 0.974 (0.907-1.000) / 0.984 (0.917-1.000) / 0.866 (0.755-0.989) | 1.039 (1.013-1.059) |

## Actual chunk crossover

Each cell is the first sampled round count with median per-process chunks/sequential P50 < 1.0; “—” means no such sampled point. The grid is 0/8/32/128 rounds, not an exact calibrated threshold. A 5% sensitivity margin was selected during analysis, not preregistered as a new acceptance limit; its thresholds are shown separately.

| Size / grain / workers / producers / shape | Sign crossover baseline → final | 5% sensitivity baseline → final |
| --- | --- | --- |
| 257/32/4/1/regular | 128 → 128 | 128 → 128 |
| 257/32/4/1/uneven | 128 → 128 | 128 → 128 |
| 257/32/4/4/regular | — → — | — → — |
| 257/32/4/4/uneven | — → — | — → — |
| 257/512/4/1/regular | — → — | — → — |
| 257/512/4/1/uneven | — → — | — → — |
| 257/512/4/4/regular | — → — | — → — |
| 257/512/4/4/uneven | — → — | — → — |
| 8192/32/4/1/regular | 128 → 128 | 128 → 128 |
| 8192/32/4/1/uneven | 32 → 32 | 32 → 32 |
| 8192/32/4/4/regular | — → — | — → — |
| 8192/32/4/4/uneven | — → — | — → — |
| 8192/512/4/1/regular | 32 → 32 | 32 → 32 |
| 8192/512/4/1/uneven | 8 → 8 | 8 → 8 |
| 8192/512/4/4/regular | 128 → 32 | 128 → 128 |
| 8192/512/4/4/uneven | 32 → 32 | 128 → 32 |

## Final consumer policy goals

UI ratios are single-task/chunks; native ratios are chunks/single-task, using identical worker command-list plans. These within-process policy goals are separate from the before/after implementation comparisons.

| Consumer / load / case | P50 / P95 / P99 policy ratio | Relative goals met |
| --- | --- | --- |
| UI / quiet / resize_preview | 0.994 (0.887-1.071) / 1.008 (0.979-1.105) / 1.132 (0.996-1.160) | False |
| UI / quiet / layout_reflow | 1.041 (1.030-1.185) / 1.127 (1.022-1.156) / 1.228 (0.740-1.415) | False |
| UI / loaded / resize_preview | 0.931 (0.927-1.030) / 1.004 (0.937-1.030) / 1.019 (1.005-1.032) | False |
| UI / loaded / layout_reflow | 1.000 (0.997-1.018) / 1.034 (0.833-1.036) / 0.995 (0.860-1.152) | False |
| Native / quiet / w4/d16384/p8 | 0.973 (0.972-0.987) / 1.046 (0.953-1.110) / 1.098 (0.945-1.122) | False |
| Native / loaded / w4/d16384/p8 | 0.951 (0.951-0.959) / 0.947 (0.942-0.963) / 0.915 (0.673-0.980) | False |

Absolute UI limit violations across both worker counts and all final processes/policies: none.

## Before/after consumer controls

| Case / workers / load / policy | Paired P50 / P95 / P99 implementation ratio |
| --- | --- |
| resize_preview / w1 / quiet / serial | 0.941 (0.862-1.209) / 0.998 (0.921-1.066) / 1.036 (0.854-1.052) |
| resize_preview / w1 / quiet / single_task | 1.007 (0.994-1.073) / 1.032 (0.904-1.081) / 1.019 (0.946-1.044) |
| resize_preview / w1 / quiet / chunks | 1.024 (0.825-1.080) / 0.990 (0.969-1.025) / 1.016 (0.963-1.056) |
| layout_reflow / w1 / quiet / serial | 0.971 (0.893-1.002) / 0.770 (0.728-0.946) / 0.705 (0.677-0.783) |
| layout_reflow / w1 / quiet / single_task | 1.051 (0.860-1.092) / 1.089 (0.954-1.089) / 1.077 (0.990-1.260) |
| layout_reflow / w1 / quiet / chunks | 1.020 (0.869-1.079) / 0.969 (0.944-1.035) / 1.028 (0.960-1.098) |
| resize_preview / w4 / quiet / serial | 1.167 (0.914-1.263) / 0.993 (0.992-1.263) / 1.095 (0.821-1.120) |
| resize_preview / w4 / quiet / single_task | 1.002 (0.989-1.038) / 1.132 (1.007-1.210) / 1.106 (1.005-1.344) |
| resize_preview / w4 / quiet / chunks | 1.127 (0.978-1.153) / 1.100 (0.942-1.216) / 1.010 (0.926-1.220) |
| layout_reflow / w4 / quiet / serial | 1.046 (1.026-1.088) / 0.920 (0.874-1.132) / 0.752 (0.700-0.856) |
| layout_reflow / w4 / quiet / single_task | 0.997 (0.978-1.096) / 1.035 (1.008-1.039) / 1.050 (0.983-1.207) |
| layout_reflow / w4 / quiet / chunks | 1.106 (1.016-1.111) / 1.080 (0.993-1.123) / 1.197 (1.012-1.308) |
| resize_preview / w1 / loaded / serial | 1.049 (1.003-1.085) / 1.093 (0.965-1.102) / 1.091 (0.877-1.178) |
| resize_preview / w1 / loaded / single_task | 1.047 (0.982-1.084) / 1.004 (0.970-1.037) / 0.977 (0.824-1.139) |
| resize_preview / w1 / loaded / chunks | 1.073 (0.982-1.110) / 1.002 (0.904-1.119) / 0.966 (0.876-1.407) |
| layout_reflow / w1 / loaded / serial | 0.987 (0.934-1.037) / 0.901 (0.847-0.928) / 0.980 (0.952-1.026) |
| layout_reflow / w1 / loaded / single_task | 0.969 (0.940-1.017) / 1.055 (0.794-1.086) / 1.006 (0.768-1.309) |
| layout_reflow / w1 / loaded / chunks | 0.974 (0.936-1.008) / 0.998 (0.880-1.002) / 0.894 (0.855-1.196) |
| resize_preview / w4 / loaded / serial | 1.059 (0.872-1.062) / 1.091 (0.840-1.204) / 1.117 (0.883-1.159) |
| resize_preview / w4 / loaded / single_task | 0.958 (0.947-1.053) / 0.960 (0.953-0.999) / 0.985 (0.871-1.039) |
| resize_preview / w4 / loaded / chunks | 1.036 (0.856-1.138) / 1.074 (0.860-1.117) / 1.080 (0.865-1.108) |
| layout_reflow / w4 / loaded / serial | 1.008 (1.005-1.053) / 1.045 (0.823-1.147) / 1.064 (0.837-1.114) |
| layout_reflow / w4 / loaded / single_task | 1.008 (1.003-1.073) / 1.051 (0.923-1.179) / 1.106 (0.938-1.217) |
| layout_reflow / w4 / loaded / chunks | 0.997 (0.967-1.076) / 1.094 (0.842-1.168) / 1.004 (0.950-1.299) |
| w4/d16384/p8 / w4 / quiet / serial | 0.985 (0.967-1.027) / 0.982 (0.981-1.005) / 0.996 (0.987-1.127) |
| w4/d16384/p8 / w4 / quiet / single_task | 0.984 (0.960-1.033) / 0.884 (0.877-1.019) / 0.834 (0.762-1.004) |
| w4/d16384/p8 / w4 / quiet / chunks | 0.983 (0.956-1.069) / 0.995 (0.930-1.070) / 0.904 (0.777-1.050) |
| w4/d16384/p8 / w4 / loaded / serial | 0.997 (0.995-0.998) / 1.004 (0.976-1.007) / 1.000 (0.935-1.003) |
| w4/d16384/p8 / w4 / loaded / single_task | 0.987 (0.980-0.989) / 1.000 (0.984-1.005) / 1.050 (0.737-1.439) |
| w4/d16384/p8 / w4 / loaded / chunks | 0.994 (0.990-0.997) / 1.002 (0.978-1.004) / 0.960 (0.959-0.979) |

## Separate instrumentation and causal attribution

Separate scheduler-attribution processes cover all ten stage histograms and
worker imbalance for each one/four worker/producer and zero/128-round case.
Selected zero-round observations below include warmup, timing, census and
shutdown, normalized by 6,656 or 26,624 dispatched tasks. They are intrusive
wall-interval observations, not uninstrumented latency percentiles.

| Metric | W/P | Baseline | Final |
| --- | --- | ---: | ---: |
| Mean task preparation, ns | 1/1 | 385.4 | 233.4 |
| Mean task preparation, ns | 4/4 | 560.0 | 318.2 |
| Mean completion, ns | 4/4 | 97.0 | 58.0 |
| Lock acquisitions per dispatch | 4/4 | 4.090 | 4.108 |
| Summed lock-wait ns per dispatch | 4/4 | 16,047.5 | 13,387.6 |
| Summed lock-hold ns per dispatch | 4/4 | 976.0 | 760.1 |
| Coordinator broadcasts / targeted signals | 4/4 | 188 / unavailable | 0 / 63 |
| Worker parks / notify-one calls | 4/4 | 1,648 / 4,569 | 2,298 / 6,632 |

Independent roots still require roughly four protected transitions. Range
publication is measured separately by the controlled 17-to-three acquisition
test and the causal burst. Worker parks/signals rose in the profiled 4/4 case;
the result does not establish a universal wakeup reduction. Wait intervals can
overlap across threads and nested stage intervals must not be added as CPU costs.

Three alternating pairs at 12:31:50 UTC compare the final profiler-compiled-out
binary `20d7a46fc16f3e84dd4ad2ed033d33b40f533b796dfeb1699547dd6f00acadc7`
with compiled-on/checker-off
`f88641baf3a4ecd432cb556c07e35923cf317869d133412018220fb1adae0190`.
Three additional pairs at 12:32:04 UTC compare that compiled-on binary with
checker-on `ff950cc6c0cacda228d432d261caf7e688c3f20d87101107966717a46eaf06f7`.
Only the declared configuration axis differs. Every process checks all 80
mode/worker/producer/work cases, exact output, complete/saturated capture counts,
histograms and loss. These samples are separate from primary acceptance timings.

For four workers/four producers/zero rounds, compiled-on versus compiled-out
`none` has paired P50/P95/P99 ratios 1.018 (1.012-1.035), 0.990 (0.970-1.010),
0.816 (0.783-1.104). Checker-on versus checker-off `none` is 1.046
(1.017-1.153), 0.995 (0.923-1.312), 0.762 (0.751-1.308). Tail/control movement
prevents treating these differences as precise instruction costs.

Within the compiled-on/checker-off processes, the following ratios compare each
mode with its own process's `none` control, at four workers/four producers/zero
rounds. Modes run in separate warmed windows; they are not simultaneous samples.

| Mode | P50 / P95 / P99 wall ratio to none |
| --- | --- |
| No-op observer | 1.016 (1.006-1.023) / 1.003 (0.983-1.095) / 1.009 (0.976-1.088) |
| Disabled capture | 0.999 (0.963-1.032) / 0.977 (0.969-1.073) / 1.073 (0.985-1.124) |
| Filtered logging | 0.988 (0.978-1.036) / 1.000 (0.937-1.040) / 0.978 (0.870-1.215) |
| Enabled synchronous logging | 1.177 (1.147-1.187) / 1.066 (1.037-1.185) / 1.193 (0.983-1.982) |
| Asynchronous logging, including flush | 1.187 (1.187-1.247) / 1.080 (1.079-1.169) / 1.208 (0.933-1.306) |
| Complete capture | 1.107 (1.091-1.127) / 1.057 (1.048-1.107) / 1.057 (0.895-1.262) |
| Saturated capture | 1.169 (1.154-1.187) / 1.084 (1.083-1.112) / 1.052 (0.832-1.137) |
| Native task capture | 1.262 (1.200-1.391) / 1.384 (1.198-1.435) / 1.276 (1.180-1.561) |
| Scheduler histograms | 1.738 (1.736-1.940) / 1.641 (1.620-1.903) / 1.613 (1.599-2.066) |

The separate untimed 256-root census records 768 requests/221,184 bytes for
none, no-op observer, disabled capture and filtered logging. Enabled logging
records 1,024/229,376. Complete capture retains 512 events/12,032 string bytes;
saturation retains eight events/188 string bytes and exposes exactly 504 drops.
Native recording prepares 1,024 requests/276,480 bytes in the census and reserves
5,750,784 vector bytes for all 26,624 recorded warmup/timing/census tasks. Snapshot
copies and recorder setup are separate from that census. Histograms reserve
5,424 bytes once per enabled pool. Profiled pending waits can additionally
allocate their measured condition adapter; ordinary waits do not.

Matched native range bursts each contain 1,028 tasks, 13,332 exported events and
2,048 paired flows, with zero pending/dropped records or missing edges. They
use the same seed/kernel, four producers/workers and 8,192 elements per producer,
grain 32/eight rounds. Each is one cold burst with intrusive recording, not a
steady-state acceptance distribution. Its child queue/body/join P50/P95/P99
intervals, in microseconds, are:

| Trace interval | Baseline | Final |
| --- | ---: | ---: |
| Child queue | 726.9/864.9/904.4 | 588.0/849.1/939.3 |
| Child body | 0.4/3.4/23.6 | 0.3/3.4/19.3 |
| Child join | 0.1/1.1/3.9 | 0.1/1.1/5.8 |
| Root body, including range preparation/publication | 766.9/834.4/834.4 | 480.6/521.3/521.3 |
| Root join | 868.2/1,079.4/1,079.4 | 775.9/950.9/950.9 |

Root intervals contain only four observations, so their P95/P99 equal the maximum.

Queue waits dwarf the typical tiny body in this deliberately contended range;
the root's body interval includes orchestration. The worse queue P99 is retained.
Intervals overlap and are wall times, not sampled CPU utilization or an exact
critical-path decomposition. OS CPU sampling was attempted but unavailable
on this host: WPR CPU recording returned `0xc5585011`. No CPU call-stack or
hardware cache-miss percentages are inferred from these stage/causal records.

## Functional validation

- Jobs/benchmark/diagnostics Release and MSVC analysis: 664 discovered/executed,
  all passed. Debug ASan: 326 executed/passed and 339 explicit checked-STL
  allocation-fault skips. Release ASan with access checking enabled executes
  all 638 jobs tests, including those fault boundaries, with no skips.
- Affected UI, UI-content, renderer-jobs and streaming consumers: 774 executed
  and passed in each of Release, MSVC analysis and ASan; one unsupported
  filesystem-link case skipped in each configuration.
- Eighteen affected translation units passed clang-tidy. Pinned formatting and
  documentation checks passed for jobs and jobs-diagnostics.
- Sixty selected concurrency/notification/capacity/queue cases repeated 100
  times: 6,000 successful runs. This is stress evidence, not race detection.
- Tooling: 591 passed with 11 native-probe skips; those same 11 passed when
  supplied the compiled jobs/UI/native executables, covering all 602 cases.

ASan retains the documented vendor/container-annotation limitations. Native
Windows TSan is unavailable. No race-freedom claim follows from these checks.

## Acceptance disposition

The final root P50/P95 ratios are 0.817/0.779 at zero rounds and 0.859/0.835 at
128 rounds. Admission throughput improves or remains within budget at every
capacity/producer point, with no median percentile regression beyond its limit.
These gains and the requested-memory reductions are useful scoped outcomes.

The remaining failures are explicit. One-worker/four-producer 128-round chains
have P50/P95/P99 ratios 1.117/1.071/1.125. Four-worker/four-producer 128-round
chains regress P99 to 1.201 (0.636-1.277). Their causes have not been isolated.
All four UI/native policy-goal groups fail despite respecting the absolute UI
time/PMR limits in this collection. Serial controls also move, so complete
consumer gains cannot be attributed to scheduling changes alone.

At 8,192 elements/grain 512/four workers/four producers, the regular median
sign crossover moves from 128 to 32 rounds; uneven already crosses at 32 and
remains there. Requiring a 5% margin leaves regular at 128 while moving uneven
from 128 to 32. That sensitivity criterion was selected during analysis. The
grid does not establish a robust lower profitable minimum for both shapes.

The following table preserves the technical disposition before the owner's
acceptance decision above. Its timing gaps are accepted limitations rather
than outstanding requirements for closing these issues.

| Issue | Delivered here | Original acceptance gaps |
| --- | --- | --- |
| #34 | Capacity/recovery correctness, transient-failure lifetime, repeated requested-memory and admission measurements within the recorded limits | Integration/review alongside the shared delivery |
| #35 | Three optimization reviews, corrected-source retest, complete synthetic/consumer reports | Chain regression budgets, profitable-work evidence and simultaneous consumer goals |
| #39 | Actionable preparation/lock attribution, complete causal flows and separate instrumentation/checker costs | Shared useful-work/consumer acceptance |
| #42 | Compact metadata, inline binding/ownership and grouped ready publication | Chain regressions and shared end-to-end targets |
| #43 | Targeted task/mailbox waits and ready-worker fast path | Shared latency/consumer budgets; no general wakeup-count win is claimed |
| #46 | Explicit policies/overrides retained with complete crossover matrix | Simultaneous consumer improvements and robust useful-work crossover |

All six issues are considered complete under the revised acceptance scope.
The recorded targets and measured results remain unchanged for historical
comparison; they must not be reported as passing. Any future optimization is
separate work. Ordinary CI validates correctness and schemas without host
wall-time assertions.
