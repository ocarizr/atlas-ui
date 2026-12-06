# Scheduler wakeup measurements

Historical report: mechanisms, timings and validation counts below describe the
recorded revisions, not necessarily the current implementation. See the
[final scheduler report](job_scheduler_revision_measurements.md) for the later
changes, measured gains, accepted limitations and completion of #34, #35, #39,
#42, #43 and #46. The original performance shortfalls remain documented.

This is the shared-queue wakeup implementation step for
[#43](https://github.com/ocarizr/atlas-ui/issues/43). It separates worker readiness
from coordinator completion/drain waits and groups shared-ready notification counts.
The weighted FIFO queues, task identities, deterministic failure selection,
origin-affine callbacks and cleanup outside scheduler locks remain in place.

## Mechanism and scope

The baseline used one `available` condition for workers, task-result waiters,
idle/drain waiters and caller-affine callback pumping. Direct submission and
terminal publication broadcast even when no new work became eligible. Independent
legacy admission used `notify_one` on that mixed-waiter condition, where a
coordinator could consume the notification intended for a worker. A second idle
condition was notified but had no waiters.

The implementation uses separate worker and coordinator conditions. All waiter
counts, queue publication and wait predicates share the scheduler mutex. Shared
publication issues `min(new_entries, waiting_workers)` calls to `notify_one`.
Waiting workers include those already notified but awaiting mutex reacquisition;
the count does not measure OS parking. One terminal task publication, legacy graph
completion or legacy graph root admission forms one notification group. Workers
that are already running discover queued work on their next selection. A
publication that finds no registered worker waits needs no worker notification.

Worker-affine callbacks still broadcast to workers because any other worker can
be ineligible. Caller-affine callbacks signal coordinators. Terminal outcomes,
observer drain and bounded-record retirement signal registered coordinators;
their different task/idle/mailbox predicates still require broadcast delivery.
`coordinator_notify_all` reports those broadcasts separately. Historical
`notify_one`/`notify_all` included both waiter domains, so their reduction alone
does not measure total notification cost. The unused idle condition is removed.
The [notification contract](job_scheduling.md#worker-and-coordinator-notifications)
describes current behavior. Grouping these signals does not implement bulk task
admission or remove per-task callback/dependency metadata.

## Reproduction

Use separate source checkouts for baseline `51074ea` and this change. Initialize
the [Windows toolchain](windows_development.md) and configure separate external
Ninja builds with `CMAKE_BUILD_TYPE=Release`, `CMAKE_CXX_COMPILER=clang++` and
`ATLAS_COMPONENTS=jobs;jobs-benchmark;jobs-diagnostics`, `ATLAS_PROFILING=auto` and
`ATLAS_JOB_SANITIZER=AUTO`, using the same pinned vcpkg products.
Build `atlas_jobs_overhead_benchmark` in both directories. Stop
other builds and tests before collecting timings.

```powershell
python -m scripts.dev.job_profile_report `
  --before ../job43-before/benchmarks/jobs_diagnostics/atlas_jobs_overhead_benchmark.exe `
  --after ../job43-after/benchmarks/jobs_diagnostics/atlas_jobs_overhead_benchmark.exe `
  --output ../job43-comparison --machine 'hardware, OS and power policy' --runs 7
```

The existing probe uses persistent workers/producers, three warmup waves and 100
timed waves per case, plus an untimed allocation census. Every wave verifies
deterministic arithmetic results. One/four workers and one/four producers execute
64 tasks per producer with zero/128 arithmetic rounds per task. Timings include
coordinator barriers, task waits, idle and handle release; startup is reported
separately. Mode `none` disables optional trace, scheduler profiling and observer
delivery. Mode `scheduler` enables intrusive mutex/stage histograms and wakeup
counters; its timings are not ordinary performance evidence. Mode `native`
retains per-worker task/body totals for imbalance observations.

Preserve the raw XML and `comparison.json`: they contain binary SHA-256 values,
UTC collection time, build policy and every sample. Compute P50/P95/P99 by nearest
rank within each run/case. Compare corresponding before/after percentiles within
each pair and summarize the seven ratios without pooling samples across runs.
Normalize scheduler counters by `(100 + 3 + 1) * tasks_per_wave`, since they also
include warmup and census work and final lifecycle observations. Allocation
censuses cover one wave and are not live/retained memory measurements.

## Local observations

Collected on 2026-12-05 at 14:49 UTC on Windows x64, Intel Core Ultra 7 265KF,
20 logical processors, Balanced power policy. Both executables used Clang 19.1.5,
Release `-O3 -DNDEBUG`, with the jobs checker and compiled diagnostics profiling
disabled. Scheduler profiling is enabled only in the separate `scheduler` cases.
No builds or tests ran during the seven alternating pairs. The baseline is
`51074eaae36b7e9b61611f6d60c3ea86c685906d`; the candidate is
[`298cdf9`](https://github.com/ocarizr/atlas-ui/commit/298cdf9).
The benchmark's workload and sampling code are unchanged; the candidate adds the
coordinator signal count to XML serialization outside measured intervals.
Raw reports and comparison metadata are retained locally and are not committed.

| Executable | SHA-256 |
| --- | --- |
| Before | `6ab168bfeaaffbf000b9807612e9460aa67045ddedd96b12d93c26983aef4da2` |
| After | `3069e59ee9447d42d4c74e08f71b58762f5079ed16dc6138446d68247c6a41f3` |

The following are medians of the seven paired after/before ratios in mode `none`;
below 1 means less elapsed time. The last column retains the run-level P95 range
to expose variation. These are observations, not agreed regression budgets.

| Workers | Producers | Rounds | P50 ratio | P95 ratio | P99 ratio | P95 ratio range |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 1 | 0 | 1.043 | 0.943 | 0.976 | 0.802–1.199 |
| 1 | 1 | 128 | 0.957 | 0.989 | 0.952 | 0.849–1.086 |
| 1 | 4 | 0 | 0.989 | 0.994 | 1.203 | 0.953–1.222 |
| 1 | 4 | 128 | 0.987 | 1.006 | 1.020 | 0.766–1.219 |
| 4 | 1 | 0 | 0.953 | 0.891 | 0.863 | 0.800–0.985 |
| 4 | 1 | 128 | 0.970 | 0.945 | 0.897 | 0.847–1.001 |
| 4 | 4 | 0 | 0.984 | 0.922 | 0.831 | 0.881–0.976 |
| 4 | 4 | 128 | 0.986 | 0.965 | 1.054 | 0.883–1.069 |

Four-worker P50 ratios improved by 1.4–4.7% and P95 by 3.5–10.9% in this sample.
P99 increased by 20.3% for one worker/four producers with empty bodies and by
5.4% for four workers/four producers with 128 arithmetic rounds, using median
paired ratios. P99 uses the second-largest of only 100 samples per run and is sensitive to
outliers: for four workers/one producer/128 rounds, its paired ratios spanned
0.599–1.774. These regressions and variation prevent a uniform speedup claim or
acceptance of a consumer latency budget from this probe.

Separate intrusive `scheduler` observations below are per completed task,
summarized as medians across runs. Before had 2.000 measured mixed-condition
notifications per task. After includes both worker and coordinator notifications;
worker-only totals would overstate the reduction. Shutdown's implicit stop-token
wakes and the baseline's unused idle-condition signals are outside these counters.

| Workers | Producers | Rounds | After worker signals | After coordinator signals | After combined signals | Empty checks before → after | Lock acquisitions before → after |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 1 | 0 | 0.618 | 0.002 | 0.619 | <0.001 → <0.001 | 4.502 → 4.557 |
| 1 | 1 | 128 | 0.407 | 0.005 | 0.415 | <0.001 → <0.001 | 4.325 → 4.338 |
| 1 | 4 | 0 | 0.120 | 0.088 | 0.220 | <0.001 → <0.001 | 4.070 → 4.076 |
| 1 | 4 | 128 | 0.082 | 0.263 | 0.346 | <0.001 → <0.001 | 4.082 → 4.104 |
| 4 | 1 | 0 | 0.858 | 0.017 | 0.873 | 0.482 → 0.117 | 5.059 → 4.663 |
| 4 | 1 | 128 | 0.777 | 0.018 | 0.801 | 0.434 → 0.090 | 4.934 → 4.573 |
| 4 | 4 | 0 | 0.150 | 0.084 | 0.234 | 0.052 → 0.010 | 4.142 → 4.104 |
| 4 | 4 | 128 | 0.095 | 0.190 | 0.283 | 0.033 → 0.005 | 4.143 → 4.124 |

Column medians need not sum to the combined median. In four-worker cases, paired
combined notification ratios fell by 56–88%, and paired empty-check ratios fell
by 75–89%. Lock acquisitions fell most with one producer, by about 8%. The
instrumented total lock-wait wall time per task fell by about 9–12% in those two
cases, while total lock-hold time per task increased by about 24–31%. Admission
now signals readiness under the scheduler mutex, and instrumentation changes the
cost of each hold. Four-producer lock-wait results were near unchanged. The
shared mutex remains a cost; fewer wakeups do not establish lower cost at every
stage or justify work stealing without a residual-contention experiment.

Native-trace cases remained fairly balanced in aggregate task counts. With four
workers/four producers/128 rounds, the median minimum/maximum worker shares were
23.6%/26.3% before and 23.9%/26.3% after. These are intrusive per-run aggregate
counts, not instantaneous utilization or proof of balanced long/uneven work.
One-wave allocation censuses in mode `none` were unchanged: 768 requests/99,328
bytes for one producer and 3,072 requests/397,312 bytes for four, for both useful
work sizes. They exclude runtime construction; the additional coordinator
condition and waiter bookkeeping are runtime storage, not measured retained
memory or an allocation reduction.

## Validation and acceptance limits

The controlled admission regression failed against the baseline: admitting a
dependent, direct ready task and legacy callback while the only worker was held
added two broadcasts and one single notification. It passes with zero additional
worker notifications. A separate fan-out test requires all four successors to
enter their bodies before any can leave, with a diagnostic deadline and release
on early exit. Existing suites exercise multiple result waiters, worker/caller
affinity, nested joins, cancellation, failure propagation, cleanup, draining and
weighted service beside urgent arrivals.

This step does not complete #43 or
[#35's shared acceptance gate](https://github.com/ocarizr/atlas-ui/issues/35).
Representative consumer improvement targets and regression budgets are not yet
agreed. The synthetic producer sweep cannot establish profitable useful-work
crossover, viewport resize/reflow latency, urgent-arrival latency under streamer
load, retained/live memory or production UI budgets. Work stealing remains an
unevaluated candidate: compare any later experiment against this improved shared
baseline and preserve or explicitly review its service/ordering contract.

Windows has no native LLVM ThreadSanitizer validation. ASan, controlled liveness
tests, static analysis and repetition do not provide equivalent race detection.

Implementation validation for `298cdf9` used external build directories and the
pinned dependencies:

- Release CTest: 256 passed, comprising 231 jobs, seven jobs-benchmark and 18
  jobs-diagnostics tests.
- MSVC ASan Debug CTest: 257 passed, including the additional checker-enabled case.
- clang-cl with clang-tidy and MSVC `/analyze` Release: 256 tests passed in each
  configuration, with compilation diagnostics treated as errors.
- Streaming/UI/renderer-jobs Release consumers: 588 passed, one skipped out of 589.
  The skipped symlink escape test reported unavailable file-symlink creation.
- `atlas_jobs_tests --gtest_repeat=100` with wakeup, profiling, completion-wait,
  callback, concurrency, lifecycle and priority filters: 84 tests per iteration,
  8,400 passing executions.
- `python -m pytest tests/tooling/test_job_profile_report.py
  tests/tooling/test_range_study.py -q`, with the compiled range benchmark selected:
  28 passed, none skipped.
- Component source formatting/documentation checks, repository links/configuration
  validation and `git diff --check` passed.
