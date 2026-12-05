# Task and dependency allocation study

## Decision

This historical experiment evaluated task/link pooling for
[JOB-09 / issue 42](https://github.com/ocarizr/atlas-ui/issues/42).
The evaluated bounded pool reduced backing allocation requests, but increased
competing-producer elapsed time and did not
materially improve the useful phased workload. Keep the existing production
allocator and scheduler. The benchmark now provides a repeatable baseline for a
future candidate; this study does not claim a production memory optimization.
The later [range dispatch study](job_range_measurements.md) evaluates reduced
per-chunk task ownership separately; it does not reinstate the rejected pool.

## Baseline reproduction and experiment provenance

The baseline is `55199d0e8ac2eb9d03d0d6c255abffa9973ec81c` plus the benchmark's
allocation-study mode. Measurements were collected on 2026-12-03, Windows x64,
20 hardware threads, Intel Family 6 Model 198 Stepping 2, MSVC 19.44.35229.0,
Release, default AUTO job sanitizer disabled. Worker affinity was not pinned.
The committed mode is documented in the [workload guide](job_workloads.md),
including its interval boundaries, schema and counter exclusions.

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc '-DATLAS_COMPONENTS=jobs;jobs-benchmark'
cmake --build --preset windows-release --target atlas_jobs_benchmark atlas_jobs_tests
./build/windows-msvc/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --allocation-study > build/jobs-allocation-study.xml
./build/windows-msvc/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --size 65536 --grain 32 --rounds 128 --workers 4 --repetitions 15 --seed 42 > build/jobs-phased-32.xml
./build/windows-msvc/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --size 65536 --grain 512 --rounds 128 --workers 4 --repetitions 15 --seed 42 > build/jobs-phased-512.xml
ctest --test-dir build/windows-msvc -C Release -L '^(jobs|jobs-benchmark)$' --output-on-failure
```

The short cases retain all 256 handles per producer until completion. Chains have
255 ordered prerequisite edges per producer. Four producers submit 1024 tasks
total. The phased workload maps and folds 65536 values, then merges in order; its
root/child structure models the dispatch patterns used by
[`paint_jobs.cpp`](../libs/ui/src/paint_jobs.cpp) and the renderer's
[`executor.cpp`](../libs/renderer_jobs/src/executor.cpp), without pretending to
measure a complete application frame.

These commands reproduce the committed baseline and correctness checks. They do
not enable a pool or reproduce the candidate: its implementation, focused tests
and lock instrumentation were local experiments and are not retained in this
branch. The candidate description and tables below are a historical evaluation,
not a second supported benchmark configuration.

For the recorded comparison, baseline and candidate binaries ran in alternating
order across five process pairs. The tables use medians of 35 short-case duration
samples and 35 separate allocation censuses, or 75 phased duration samples and five
censuses. Worker-runtime and metadata-cache creation were excluded; warmup used
the measured topology. Request and byte counts follow the workload guide's census
contract and do not measure live memory or process working set.

## Candidate evaluated

The local prototype used runtime-owned, concurrent metadata storage for
`allocate_shared<task_state>`, `allocate_shared<task_marker>`, successor links,
cycle edges and temporary publication lists. Splices used the same runtime's
resource. A shared allocator retained storage through the final weak control
block, so completed handles did not keep the scheduler alive. The ready-queue
list, payload allocation, prerequisite validation containers and scheduler mutex
were unchanged.

Seven power-of-two classes covered 32 through 2048 bytes, aligned to
`max_align_t`. Each retained at most 64 freed blocks, bounding cached backing
storage at 260096 bytes per runtime, excluding allocator metadata and live
objects. Larger or unusually aligned allocations bypassed the cache. Misses and
overflow returned through replaceable aligned new/delete outside the cache lock.
Object destruction preceded raw block recycling. Live handles prevented reuse;
pooling was never allowed to overwrite a retained result. Size-class rounding
increased some live allocations, so fewer requests did not imply less memory.

A first version with one cache mutex regressed concurrent short tasks. Splitting
locks by size class still failed the throughput gate; the results below describe
that second candidate. Both prototypes were removed from production sources.
The prototype's six focused tests covered reuse under upstream exhaustion,
bounded cache release, failed misses, unusual alignment/size, final weak-owner
release and cross-thread deallocation. Three reuse/bound tests failed against a
forwarding-only resource before implementation. All six and the existing 209 job
tests passed with the completed candidate. That is behavioral evidence, not race
detection or exhaustive allocator verification.

## Allocation and duration results

Results are local observations; they are not CI performance thresholds. No
application-wide speedup is inferred. The replacement allocator must also cover
the pool's upstream: routing misses through a runtime-DLL implementation of
`new_delete_resource()` can bypass the census and exaggerate the reduction.

| Case | Workers | Baseline requests | Pool requests | Baseline median us | Pool median us |
| --- | ---: | ---: | ---: | ---: | ---: |
| Roots, 1 producer | 1 | 2817 | 1796 | 472.3 | 492.8 |
| Chains, 1 producer | 1 | 3837 | 2308 | 531.7 | 559.2 |
| Roots, 4 producers | 1 | 11282 | 7957 | 1656.6 | 1914.2 |
| Chains, 4 producers | 1 | 15362 | 9999 | 1879.8 | 2366.6 |
| Roots, 1 producer | 4 | 2817 | 1796 | 693.8 | 782.1 |
| Chains, 1 producer | 4 | 3837 | 2309 | 786.6 | 804.2 |
| Roots, 4 producers | 4 | 11282 | 7957 | 1886.3 | 2244.6 |
| Chains, 4 producers | 4 | 15362 | 10000 | 2279.4 | 2769.1 |

Four-producer elapsed time increased by 16–26% with one worker, and 19–21% with
four workers. The candidate took longer despite roughly 29–40% fewer requests.
The measurements do not isolate the contributions of cache locking, ownership,
size-class rounding or other effects, and do not prove that all pooling strategies
regress.

Four-worker requested backing bytes, measured independently of timing:

| Case | Baseline bytes | Pool bytes |
| --- | ---: | ---: |
| Roots, 1 producer | 423975 | 360775 |
| Chains, 1 producer | 460695 | 371167 |
| Roots, 4 producers | 1696423 | 1682375 |
| Chains, 4 producers | 1843303 | 1723367 |

The retained-handle burst largely exhausted the 64-block cache. For four-producer
roots, requested backing bytes fell less than 1%, despite 29% fewer requests.
Concurrent release/reuse can vary the candidate census slightly between runs.

| Phased grain | Baseline requests / bytes | Pool requests / bytes | Baseline median ms | Pool median ms |
| --- | ---: | ---: | ---: | ---: |
| 32 | 59417 / 7559120 | 41075 / 7221536 | 12.9720 | 13.2254 |
| 512 | 3767 / 479120 | 2290 / 324256 | 5.7139 | 5.6963 |

All phased runs matched checksum `12723160819095016080`. The coarse-grain timing
difference was under 1%; fine-grain execution was about 2% slower with the pool.
These useful-work observations do not establish a material speedup.

## Scheduler lock observations

A separate diagnostic build replaced only the scheduler mutex with a timed
BasicLockable wrapper. `lock()` sampled `steady_clock` immediately before the
underlying lock and immediately after acquisition. `unlock()` sampled before
releasing it. Totals were emitted after draining/joining workers. Condition
variables used `condition_variable_any` so waits released/reacquired the wrapper;
parked time was excluded from hold time. Cache locks were not included.

The wrapper adds clock/counter overhead and changes condition-variable plumbing.
Acquisition duration includes uncontended lock cost, scheduling and preemption,
not only blocked time. These totals are diagnostic observations from one run,
not a subtraction to apply to uninstrumented wall times. Each runtime includes
warmup, seven timed batches, seven census batches and teardown. This diagnostic
run preceded producer-vector preallocation in the final benchmark; its totals
must not be treated as a matched decomposition of the final duration samples.
Four-worker totals:

| Case | Baseline acquisitions | Baseline acquire / hold ms | Pool acquisitions | Pool acquire / hold ms |
| --- | ---: | ---: | ---: | ---: |
| Roots, 1 producer | 20524 | 31.18 / 3.86 | 20588 | 29.63 / 3.67 |
| Chains, 1 producer | 22432 | 34.02 / 4.76 | 21667 | 31.92 / 4.23 |
| Roots, 4 producers | 63255 | 143.75 / 9.56 | 63720 | 154.14 / 9.97 |
| Chains, 4 producers | 66911 | 168.70 / 12.56 | 66708 | 172.22 / 13.23 |

These observations support keeping scheduler contention distinct from allocation
count. The pool did not eliminate scheduler acquisitions or consistently reduce
their aggregate acquisition duration. A scheduler redesign would need its own
fairness, notification affinity, failure, cancellation and shutdown validation.

## Limits and next evidence

This study does not measure the full editor/runtime, retained process RSS, cache
misses, or arbitrary workloads. A different bounded allocator or ownership/layout
change may perform differently. Reconsider pooling when a candidate reduces
measured cost across useful work and competing producers, with explicit retained
memory limits and handles that survive runtime teardown. Fewer allocation calls
alone did not justify this candidate's extra ownership and synchronization.
