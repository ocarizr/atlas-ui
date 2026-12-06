# Explicit range policy measurements

Historical report: mechanisms, timings and validation counts below describe the
recorded revisions, not necessarily the current implementation. See the
[final scheduler report](job_scheduler_revision_measurements.md) for the later
changes, measured gains, accepted limitations and completion of #34, #35, #39,
#42, #43 and #46. The original performance shortfalls remain documented.

## Decision and scope

Expose [explicit range assignment](job_range_policy.md), retaining per-chunk
dispatch by default and offering bounded callbacks on one scheduled task.
Small cheap ranges benefit from avoiding child admission; heavier ranges can
benefit from parallel chunks. These observations support a caller-controlled
choice, without establishing a portable automatic threshold.

This is a within-executable comparison of supported policies, sequential work
on producers and benchmark-only runners. It is not a before/after scheduler
storage or queue optimization. It does not complete
[#46's representative-consumer acceptance](https://github.com/ocarizr/atlas-ui/issues/46).
Follow-up integration and consumer evidence are tracked in the
[consumer acceptance report](job_consumer_acceptance.md); the synthetic report
below retains its original source, scope and limitations.

## Method and provenance

Collection began 2026-12-05 at 20:23:03 UTC. Source revision
`57e2b40bedacb248ef3811848b18a99d7c4aaee2`, executable SHA-256
`2e7a3072d95f34ebffac9d2641d19cc7cef07776ec06517dca2d4697c06b8b1d`.
Intel Core Ultra 7 265KF, 20 logical threads, Windows x64 10.0.26300,
Balanced power policy, no pinned affinity. MSVC 19.44.35229.0, CMake 3.31.6,
Release, pinned manifest dependencies, AUTO declared-access checker disabled.
No observer, native trace or scheduler profiler was enabled. Builds and tests
were stopped during collection; operating-system scheduling remains uncontrolled.

Three consecutive `atlas_jobs_benchmark --range-study` processes retained raw
schema-2 XML outside tracked source. Each process has 132 cases: 257/8192
elements, grains 32/512, zero/8/32/128 arithmetic rounds, one/four workers,
one/four producers and regular/uneven shapes, plus four empty/tiny cases.
Each case has three warmups and 100 samples per strategy with rotating starting
positions and alternating traversal direction. Every output element is checked
after every wave. Inputs, workers and producers persist outside measured waves.
The [study guide](job_range_study.md) defines the arithmetic, intervals and schema.

Times are microseconds: medians of three run-level nearest-rank P50/P95/P99
values. Ratios are medians of within-run ratios; ranges retain all three process
ratios. Do not pool runs or infer ratios from rounded displayed median times.
Elapsed time includes coordinator barriers, root submission, execution, joins,
idle and handle cleanup. Root submission excludes asynchronous range preparation.
The producer-sequential strategy runs equivalent work concurrently on each
producer; it is not one thread processing all producers' ranges.

Separate census waves count allocation requests/requested bytes and actual
scheduler tasks. Counters are disabled for timing. Separate bounded-admission
waves verify record release; their cumulative peaks are not per-strategy memory
measurements. These counts do not measure live/retained bytes or RSS. Disabled
versus enabled profiling cost was not measured in this collection.

## Small work and the cost crossover

Four workers, one producer, regular work. Entries are P50 elapsed microseconds;
the ratio compares `single_task` with `chunks` within each run.

| Elements / grain / rounds | Producer sequential | Chunks | Single task | Single/chunks ratio (run range) |
| --- | ---: | ---: | ---: | ---: |
| 257 / 32 / 0 | 10.0 | 41.8 | 12.7 | 0.294 (0.290–0.304) |
| 8192 / 512 / 0 | 21.0 | 71.3 | 28.0 | 0.421 (0.380–0.447) |
| 8192 / 512 / 8 | 40.0 | 73.8 | 49.9 | 0.676 (0.601–0.792) |
| 8192 / 512 / 32 | 186.2 | 114.6 | 185.4 | 1.618 (1.581–1.638) |
| 8192 / 512 / 128 | 1128.1 | 417.5 | 1151.2 | 2.786 (2.661–2.816) |

At fixed size/grain, raising useful work reverses the preferred supported policy:
single-task P50 wins at eight rounds, while chunks win at 32 and 128 rounds in
all three processes. This brackets a synthetic P50 crossover, not a calibrated
threshold for arbitrary callbacks or a guarantee for every percentile. The
producer reference still beats both scheduled paths for cheap input.

| Elements / grain / rounds / policy | P50 | P95 | P99 | Root submission P50 |
| --- | ---: | ---: | ---: | ---: |
| 257 / 32 / 0 / chunks | 41.8 | 56.0 | 61.1 | 2.5 |
| 257 / 32 / 0 / single task | 12.7 | 14.7 | 17.9 | 2.6 |
| 8192 / 512 / 32 / chunks | 114.6 | 157.5 | 189.1 | 4.4 |
| 8192 / 512 / 32 / single task | 185.4 | 320.5 | 371.9 | 4.7 |
| 8192 / 512 / 128 / chunks | 417.5 | 529.4 | 600.3 | 9.0 |
| 8192 / 512 / 128 / single task | 1151.2 | 1629.6 | 2318.8 | 8.6 |

The small-range root call remains around 2.5 microseconds in both modes. Its
elapsed reduction occurs after submission and must not be reported as a matching
API-latency improvement. P99 is especially sensitive to unpinned execution; the
three process distributions remain observations, not CI wall-time limits.

## Uneven work, competing producers and runners

8192 elements, 32 rounds, four workers. Uneven work makes the first quarter eight
times heavier. All values are P50 elapsed microseconds.

| Grain / producers / shape | Producer sequential | Chunks | Single task | Partitions | Claim 1 | Claim 8 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 32 / 1 / uneven | 725.5 | 711.5 | 766.6 | 634.7 | 299.5 | 276.2 |
| 32 / 4 / regular | 297.2 | 2305.5 | 357.6 | 318.3 | 372.5 | 316.3 |
| 512 / 1 / uneven | 727.3 | 288.1 | 761.6 | 636.0 | 272.1 | 662.0 |

Fine-grain competing producers benefit from avoiding per-chunk tasks: the
single/chunks P50 ratio is 0.155 (0.142–0.161). Its P95/P99 are 514.3/575.7,
versus chunks' 2654.0/2760.9. The concurrent producer-sequential reference
remains faster; this does not establish a jobified consumer win over that
reference.

For coarse uneven input, single-task P50 regresses to a ratio of
2.673 (2.633–2.699). Static partitions and claim-8 also regress: their ratios
are 2.208 (2.190–2.275) and 2.298 (2.281–2.378), respectively. Claim-1 has
ratio 0.944 (0.941–0.973). At fine grain the same claim-8 assignment has ratio
0.388 (0.380–0.400). This reproduces the assignment tradeoff in the
[schema-1 study](job_range_measurements.md); reducing allocations alone does not
select a runner policy. These alternatives remain benchmark-only.

Separate one-producer censuses, independent of primary timing:

| Elements / grain / policy | Tasks | Allocation requests | Requested bytes |
| --- | ---: | ---: | ---: |
| 257 / 32 / chunks | 10 | 109 | 13888 |
| 257 / 32 / single task | 1 | 10 | 1432 |
| 8192 / 32 / chunks | 257 | 2826 | 355736 |
| 8192 / 32 / single task | 1 | 10 | 1432 |
| 8192 / 512 / chunks | 17 | 186 | 23576 |
| 8192 / 512 / single task | 1 | 10 | 1432 |

The single-task policy preserves the same logical callback spans while avoiding
internal child task allocation. Callback-created descendants are outside these
kernels. This census does not measure retained result state or peak live memory.

## Validation and limits of this comparison

Test-first native compilation rejected the missing policy API, and the schema
test rejected schema 1 before the implementation changed. Out-of-tree Release,
MSVC `/analyze` and clang-tidy each passed 351 CTest checks. Debug ASan passed
272 checks with 80 intentional allocation-interceptor skips. Consumer Release
passed 588 checks across UI, streaming and renderer jobs, with one unsupported
filesystem-link test skipped. These are regression checks, not measured
consumer performance evidence. Explicit clang-tidy analysis included the
benchmark headers. Selected pytest range/storage schema checks passed seven
cases; pinned formatting, documentation and repository checks passed.

Empty/tiny/uneven ranges, exact coverage, grain bounds, asynchronous worker
execution, policy validation, cancellation, failure, admission, access conflicts,
parent-owned input and callback-created descendant joins are covered locally.
The full collection verified outputs, task counts and admission-record cleanup.

The crossover is workload-, machine- and percentile-specific. No consumer
improvement targets or regression budgets were established by this synthetic
collection. It does not measure representative resize/reflow or renderer
performance, competing streamer I/O, urgent arrivals, cancellation latency or
live/retained memory. Consumer integration and acceptance were outside this
comparison. Smaller task counts and single-task fallback do not demonstrate
the lower underlying parallel orchestration cost owned by #42/#43; the
benchmark-only runners still have different observation/failure contracts.
