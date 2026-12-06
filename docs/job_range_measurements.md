# Range orchestration measurements

Historical report: mechanisms, timings and validation counts below describe the
recorded revisions, not necessarily the current implementation. See the
[final scheduler report](job_scheduler_revision_measurements.md) for the later
changes, measured gains, accepted limitations and completion of #34, #35, #39,
#42, #43 and #46. The original performance shortfalls remain documented.

## Decision

Bounded runners reduced elapsed time in the measured fine-grain ranges. Fixed
contiguous partitions and eight-chunk claims both regressed uneven coarse-grain
work. The production range implementation remains unchanged; the experiment does
not validate replacement admission, diagnostics or failure/cancellation semantics.
These results advance [#42](https://github.com/ocarizr/atlas-ui/issues/42) without completing it or
[#35's consumer acceptance](https://github.com/ocarizr/atlas-ui/issues/35).

This is a comparison of benchmark-local ownership/assignment alternatives using
the current scheduler, not a before/after production optimization. It does not
evaluate amortized publication of independently observable chunk records.

## Method and provenance

Collection started 2026-12-05 at 01:21 UTC (December 4 locally). Intel Core Ultra 7
265KF, 20 logical threads, Windows x64 10.0.26300.0, Balanced power, no pinned
affinity. MSVC 19.44.35229.0, CMake 3.31.6, Release, pinned manifest dependencies,
AUTO declared-access checker disabled, no observer, native trace or scheduler
profiler. Builds and tests were stopped during collection.

Production sources are `04f54e94794f83d9316894f866ff911998a126c1`. The benchmark
implementation is retained in `4222af233c82aea8485c0bff4dfb69c2768ca054`.
The executable SHA-256 was
`e2f4130bbb44235ad9e134fc998efd70839f5ae7553b0b7860f88f36f6053eb6`.
Seven consecutive full-mode processes retained all raw XML outside tracked source.
Each process has 68 cases, 100 samples per strategy/case, three warmups per
strategy and separate census/lifecycle waves. The [probe guide](job_range_study.md)
defines intervals, traversal order, workload equivalence and schema. Paired samples
reverse traversal, but only three of the six strategies occupy the first position;
the collection does not fully balance starting positions.

Times below are medians of seven run-level nearest-rank percentiles, in
microseconds. Ratios are medians of seven within-run strategy/baseline ratios;
their ranges preserve process variation. Ratios of displayed median times can
therefore differ from displayed paired ratios. Every wave checked every output
element; censuses also checked submitted-task counts. Bounded lifecycle waves
released all admission records.

## Fine-grain useful work

8192 elements per producer, grain 32, 32 rounds per element, four workers.
Uneven work gives the first quarter of elements eight times the arithmetic.
Multiple producers run equivalent sequential work concurrently on their producer
threads; this is an explicit competing-producer reference, not one serial thread
processing every producer's range.

| Producers / shape | Sequential P50 | Public chunks P50 | Partitions P50 | Claim 1 P50 | Claim 8 P50 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 / regular | 195.5 | 757.5 | 112.5 | 126.2 | 107.0 |
| 1 / uneven | 777.4 | 697.0 | 657.6 | 320.3 | 285.0 |
| 4 / regular | 294.5 | 2334.1 | 306.1 | 362.2 | 304.1 |
| 4 / uneven | 1008.2 | 2724.3 | 981.3 | 949.5 | 882.3 |

Fine-grain claim-8 P50 ratios versus public chunks:

- One producer, regular: 0.140 (0.136–0.146).
- One producer, uneven: 0.413 (0.397–0.436).
- Four producers, regular: 0.133 (0.130–0.142).
- Four producers, uneven: 0.323 (0.314–0.345).

The runner alternatives are faster than public chunk dispatch in these cases,
including competing producers. They also change task ownership and diagnostics;
the comparison does not isolate task count as the sole cause. Four-producer
regular runner timings do not establish a useful-work advantage over the
concurrent sequential reference.

| Producers / shape / strategy | P50 | P95 | P99 | Root submission P50 |
| --- | ---: | ---: | ---: | ---: |
| 1 / regular / chunks | 757.5 | 905.7 | 1016.3 | 12.9 |
| 1 / regular / claim 8 | 107.0 | 175.5 | 208.0 | 13.0 |
| 4 / regular / chunks | 2334.1 | 2618.2 | 2730.5 | 18.4 |
| 4 / regular / claim 8 | 304.1 | 378.4 | 444.4 | 18.5 |
| 4 / uneven / chunks | 2724.3 | 3116.2 | 3262.5 | 27.0 |
| 4 / uneven / claim 8 | 882.3 | 1117.5 | 1232.0 | 25.7 |

Root submission stays similar because it admits only the root; it excludes
asynchronous child preparation/publication. It must not be used to claim an
equivalent reduction in caller API latency. Baseline fine-grain P50 ranged
702.7–779.2 microseconds across processes for one regular producer and
2149.0–2400.1 for four. Unpinned execution and process-level variability remain
material; these observations are not universal timing thresholds.

## Coarse-grain regressions and assignment

The same 8192-element, 32-round cases with grain 512 and four workers:

| Producers / shape | Public chunks P50 | Partitions P50 | Claim 1 P50 | Claim 8 P50 |
| --- | ---: | ---: | ---: | ---: |
| 1 / regular | 112.6 | 117.0 | 96.8 | 144.2 |
| 1 / uneven | 300.9 | 670.6 | 290.9 | 701.6 |
| 4 / regular | 334.6 | 281.6 | 264.7 | 307.6 |
| 4 / uneven | 901.0 | 940.4 | 861.8 | 936.6 |

One uneven producer has only 16 logical chunks. An eight-chunk claim admits only
two useful claim groups; the first contains all four heavy chunks. Its P50 ratio
is 2.331 (2.229–2.393), despite the reduced allocation count.
Contiguous partitions similarly concentrate heavy work: ratio
2.222 (2.135–2.275). Cyclic assignment without a shared claim
counter has ratio 1.073 (1.055–1.082); single-chunk claiming has
ratio 0.960 (0.928–0.986). These results alone are insufficient
to choose production policy.

For four regular producers at grain 32, cyclic assignment's ratio was
0.148 (0.145–0.158), versus 0.158 (0.153–0.165)
for claim 1. Single-chunk claiming had the higher median ratio in this case.
This experiment does not isolate cache coherence, queueing, work placement or
counter contention as causal components.

## Allocation requests

Separate Release censuses over the same 8192-element cases:

| Grain / producers / strategy | Submitted tasks | Requests | Requested bytes |
| --- | ---: | ---: | ---: |
| 32 / 1 / chunks | 257 | 3340 | 407128 |
| 32 / 1 / any runner | 5 | 64 | 7928 |
| 32 / 4 / chunks | 1028 | 13360 | 1628512 |
| 32 / 4 / any runner | 20 | 256 | 31712 |
| 512 / 1 / chunks | 17 | 220 | 26968 |
| 512 / 1 / any runner | 5 | 64 | 7928 |
| 512 / 4 / chunks | 68 | 880 | 107872 |
| 512 / 4 / any runner | 20 | 256 | 31712 |

Sequential waves submitted no tasks and issued no counted allocation requests.
All runner assignments have the same task/payload ownership topology. Their
allocation savings do not distinguish assignment quality: claim 8 and partitions
still regress the coarse uneven case. These are successful replacement-new
requests/bytes, not live memory, retained bytes, allocator overhead or RSS.
Bounded lifecycle checks establish reservation release, not a peak-memory bound.

## Local correctness checks

The out-of-tree MSVC Release build passed 236 CTest checks: 229 jobs tests and
seven benchmark checks. Debug ASan with the declared-access checker and Release
MSVC `/analyze` each passed all seven benchmark checks. Clang-tidy analysis
explicitly included the new benchmark headers and passed after review fixes.
Selected pytest schema, allocation-impact and profiling-report tests passed 31
cases. Pinned source formatting/documentation and repository checks also passed.

These checks validate the experiment and existing scheduler behavior. They do not
validate new production range behavior, since none is introduced here.

## Acceptance limits

The measured tradeoffs do not select a universal assignment policy. A production
batch path must preserve or explicitly redefine chunk observation/failure contracts and
validate allocation-failure cleanup, atomic/partial admission, descendant input
and scratch lifetimes, retained handles, cancellation and urgent-priority work.
The public path currently permits partial chunk admission; a production change
must coordinate reservations with [#34](https://github.com/ocarizr/atlas-ui/issues/34)
and publication/notification with [#43](https://github.com/ocarizr/atlas-ui/issues/43).

This comparison did not apply consumer improvement targets or regression budgets;
those acceptance requirements belong to #35. It also does not sweep enough
useful-work values to establish the minimum profitable chunk size, reproduce
resize/reflow or renderer behavior, or
measure competing storage. This evidence did not satisfy #42's original
consumer targets. These experimental runner strategies remain outside the
production API; see the final report for the later delivery and acceptance.
