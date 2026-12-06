# Range policy consumer acceptance

On 2026-12-06, the project owner accepted the measured jobs-library gains and
concluded #34, #35, #39, #42, #43 and #46 without requiring the remaining relative
performance targets. See the [final acceptance decision](job_scheduler_revision_measurements.md).
The original targets, failures and open-gate statements below are historical
evidence, superseded for issue closure by that decision. Correctness and
resource-lifetime requirements remain in force; no target is reclassified as
passing and further optimization is separate work.

The [subsequent scheduler revisions](job_scheduler_revision_measurements.md)
repeat these unchanged consumer goals alongside admission, metadata, queue and
useful-work crossover measurements. Their correctness and allocation results
must be assessed separately from this timing gate.

## Pre-comparison scope and targets

The policy comparison uses the authored 2,329-node resize/reflow preview and
native D3D12 recording, with explicit coordinator-sequential, worker-single-task
and worker-chunk overrides. It also repeats beside one persistent loose-file
streamer producer on the same pool. The producer waits externally; CPU jobs
only process ready work. Warm cached file reads do not represent cold storage.

Baseline source is `ee83276`, MSVC Release on the Core Ultra 7 265KF Windows x64
host described in [the range report](job_range_policy_measurements.md).
Three baseline processes ran before candidate comparisons, with builds/tests
stopped. UI used the existing 100-frame probe and exact output checks; renderer
used the existing seven retained CPU submission samples on D3D12 WARP. These
exploratory renderer samples establish scale, not reliable P99 acceptance.

Baseline run ranges below are microseconds, retaining each process separately:

| Case / policy | P50 range | P95 range | P99 range |
| --- | ---: | ---: | ---: |
| Resize / serial | 1625.7–1793.4 | 2143.0–2214.2 | 2227.0–2517.7 |
| Resize / chunks | 1917.6–2084.1 | 2485.9–2934.7 | 2751.7–3377.2 |
| Reflow / serial | 1066.0–1121.1 | 1558.5–1847.1 | 1914.7–2446.2 |
| Reflow / chunks | 1357.4–1408.0 | 1815.6–2246.8 | 2032.1–2460.3 |

Dense retained PMR was 2,653,085 bytes; peak was 4,778,949 serial and
4,779,077 with chunks. P95/P99 process variation is material. Subsequent policy
comparisons must therefore use within-run rotating order and repeated ratios,
rather than selecting the fastest process or comparing rounded historical times.

The existing [UI comparison limits](ui_frames.md) remain 25 microseconds P95
for the 27-node menu, 2.5 milliseconds P95 for dense previews, and 5 MiB peak
requested PMR per dense instance. Preserve exact geometry, painter order and
model ticks, zero leaked PMR, and bounded streamer output reservations.

Before comparing candidates, select these local four-worker goals: reduce median run-level
P50 and P95 by at least 10% against forced chunk scheduling in both resize and
reflow, with median P99 no more than 10% worse. Retain explicit sequential and
chunk overrides. Do not change the coordinator-sequential production default
on the strength of a fallback-only win. The dense UI frame dominates scheduler
overhead, so these are consumer goals rather than synthetic nanosecond limits.
The original absolute limits apply independently; a relative improvement does
not excuse exceeding them.

Renderer comparison must retain a large eligible parallel path and compare
equal draw/pass plans, actual command-list counts and exact readback. Report
P50/P95/P99 over 100 retained samples, with GPU waits/readback outside CPU timing.
Target at least 10% P50/P95 improvement against one worker task on a sufficiently
large recording case, without relaxing correctness or admission limits. WARP
CPU contention may fail this goal; report that result rather than selecting an
unsupported default. No renderer deadline is inferred from the exploratory
seven-sample baseline.

Repeat timing with instrumentation disabled, and keep allocation/PMR censuses
and enabled diagnostic capture separate. Use rotating policy order and retain
raw samples and run-level ratios. Timing goals remain local review gates;
ordinary CI validates correctness and schema without wall-time assertions.
Live requested PMR and streamer residency are scoped measurements, not RSS or
complete scheduler retained-memory measurements. Record any unmet gate explicitly.

## Collection and reproduction

The integration and probes are committed at
`7450a2c57bcdf869a43cbe64c2e053cb4a02cec6`. Main collection began
2026-12-05 21:31:45 UTC; separate alternating instrumentation pairs began at
21:49:56 UTC. Hardware was a Core Ultra 7 265KF, 20 logical threads, RTX 5070 Ti,
Windows x64 10.0.26300, Balanced power, without pinned affinity. MSVC
19.44.35229.0, CMake 3.31.6, Release, pinned prepared dependencies. Primary timing
disabled the access checker, trace capture and profiling compilation.

Executable SHA-256 values:

- UI: `757f8a7a407f6857e4524d89d426d30caee6c785a3c8596d35db79f7d6db2ef1`.
- Renderer: `aeb25c484c619e78bc5c8f91ba036e38566584274621bf2be57334c10b2f6080`.
- Profiling UI: `a06b07a1210bc6ff19cd83de927140bdbde1b04109565f76d27aa44e4c813af4`.

Three main rounds alternated quiet/loaded process order. Each UI process rotated
three policies across 100 retained frames per each of six scenarios, after five
warmups. One/four-worker processes were separate. Each native process covered
64/4096/16384 draws, one/eight passes, one/four workers and three policies, with
100 samples after three warmups per case. Both worker policies used the same
four command lists; the coordinator reference used one list. Every frame checked
geometry/model/painter equivalence or exact native readback. GPU waits/readback,
output verification and reporting were outside CPU timing. These intervals do
not measure presentation, GPU throughput or sustained storage throughput.

Raw samples/reports remain outside tracked source. Tables give medians of three
run-level nearest-rank percentiles in microseconds. Ratios use paired run-level
percentiles, retaining the minimum/maximum ratios rather than pooling processes.
The exploratory baseline above establishes noise and goals; candidate conclusions
use the rotating override comparison within the new executable, not subtraction
of historical binary timings. Builds and tests were stopped during collection.

The load used one persistent external producer, a 4-MiB isolated scratch file,
rotating verified 256-KiB reads through `asset_streamer`, one outstanding read and
one high-priority CPU arrival per completed read. Source creation/startup and
shutdown were untimed. File pages were warm; no CPU worker waited on I/O. After
each scenario the producer joined, the streamer drained, residency returned to
zero and the scratch source was removed. Allocation censuses ran separately
after load stopped. Enabled profiling was measured separately with alternating
capture order; those runs are excluded from primary acceptance.

```powershell
. ./scripts/initialize_toolchain.ps1
cmake -S . -B ../atlas-consumer-policy -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release '-DATLAS_COMPONENTS=ui;ui-content;renderer-jobs;streaming'
cmake --build ../atlas-consumer-policy --parallel 6
ctest --test-dir ../atlas-consumer-policy --no-tests=error --output-on-failure
../atlas-consumer-policy/benchmarks/ui_content/atlas_ui_readiness_benchmark.exe
../atlas-consumer-policy/benchmarks/ui_content/atlas_ui_readiness_benchmark.exe --load --workers=1
../atlas-consumer-policy/benchmarks/renderer/atlas_renderer_benchmark.exe --policy
../atlas-consumer-policy/benchmarks/renderer/atlas_renderer_benchmark.exe --policy-load
```

Repeat UI with `--workers=1`, `--load`, and no arguments for the complete matrix.
Renderer `--policy-smoke --warp` checks correctness without a display. A separate
Release build with `ATLAS_PROFILING=on` supports no-capture runs, `--profile`
for full captured timing and `--trace` for a short Chrome trace. Full reports
retain raw samples and untimed allocation/PMR observations. CI smoke modes check
correctness; they do not enforce timing goals.

## UI results and policy decision

Four workers, 2,329 nodes. `chunks` is the existing forced-worker candidate;
`single_task` retains its dependency frontiers and callback intervals.

| Case / load | Policy | P50 | P95 | P99 |
| --- | --- | ---: | ---: | ---: |
| Resize / quiet | Coordinator | 1216.7 | 1848.5 | 1930.0 |
| Resize / quiet | Chunks | 1580.8 | 2287.0 | 2586.0 |
| Resize / quiet | Single task | 1536.9 | 2205.6 | 2354.1 |
| Reflow / quiet | Coordinator | 1004.9 | 1432.3 | 1669.1 |
| Reflow / quiet | Chunks | 1306.7 | 1755.3 | 2400.8 |
| Reflow / quiet | Single task | 1234.7 | 1726.2 | 1971.3 |
| Resize / loaded | Coordinator | 1246.6 | 1759.8 | 1948.2 |
| Resize / loaded | Chunks | 1372.9 | 1950.8 | 2104.8 |
| Resize / loaded | Single task | 1404.5 | 1946.7 | 2153.1 |
| Reflow / loaded | Coordinator | 983.1 | 1328.0 | 1624.3 |
| Reflow / loaded | Chunks | 1123.5 | 1556.7 | 1788.2 |
| Reflow / loaded | Single task | 1125.2 | 1485.7 | 1769.2 |

Paired single/chunks ratios:

| Case / load | P50 ratio (run range) | P95 ratio (run range) | P99 ratio (run range) |
| --- | ---: | ---: | ---: |
| Resize / quiet | 0.948 (0.907–0.997) | 0.983 (0.924–1.004) | 0.896 (0.851–1.018) |
| Reflow / quiet | 0.945 (0.921–1.001) | 0.958 (0.935–1.045) | 0.874 (0.814–0.975) |
| Resize / loaded | 1.023 (1.000–1.055) | 1.021 (0.971–1.103) | 1.023 (1.006–1.092) |
| Reflow / loaded | 0.993 (0.988–1.023) | 0.953 (0.892–1.014) | 0.989 (0.973–1.044) |

The 10% P50/P95 improvement goal fails. Loaded resize regresses slightly despite
fewer allocations. Keep coordinator-sequential production defaults and explicit
overrides; there is no evidence to select single-task execution automatically.
The coordinator reference remains faster than both worker policies.

For quiet resize, independently measured median owner dispatch/layout/paint
intervals were 393.5/532.9/619.2 for single-task and 322.8/567.6/675.3 for chunks.
For loaded resize they were 351.2/418.6/571.0 and 310.1/426.2/576.0. Layout and
paint improvements do not establish a matching full-frame gain. These component
medians are not an additive percentile decomposition; layout includes capture,
preparation, calculation and publication, and paint includes capture/preparation,
tessellation, joining and old-packet release. Exact queue-delay attribution is
not available from the uninstrumented samples.

Single-task scheduling admits at most one layout and one paint job per changed
dense frame, versus nine each for chunks. Separate dense censuses counted 32
C++ requests/4,248 requested bytes for single-task and 216/26,648 for chunks;
coordinator execution counted 10/1,512. Requested PMR peak stayed 4,779,077 bytes
for both worker policies, retained PMR 2,653,085, with zero live PMR after policy
destruction. The coordinator peak was 4,778,949. Allocation savings do not prove
a memory or latency improvement for the full application.

All four-worker primary resize/reflow P95 observations stayed below 2.5 ms;
the highest single-task resize P95 was 2247.8 quiet and 2001.5 loaded. Menu P95
stayed below 25 microseconds; requested dense PMR stayed below 5 MiB. One-worker
quiet single/chunks P50/P95 ratios were 0.943/0.980 for resize and 1.002/0.999
for reflow. Loaded one-worker ratios were 0.938/0.968 and 0.923/0.897. Worker count
and competition change the crossover, so element count is insufficient policy input.

## Native renderer crossover

Four-worker CPU submission intervals on RTX 5070 Ti, with exact readback outside
timing. Worker assignments have equal command-list plans; the coordinator has a
different one-list plan and therefore is an end-to-end reference, not an isolated
measurement of scheduler overhead.

| Draws / passes / load | Policy | P50 | P95 | P99 |
| --- | --- | ---: | ---: | ---: |
| 64 / 1 / quiet | Coordinator | 46.0 | 63.7 | 71.6 |
| 64 / 1 / quiet | Single task | 79.9 | 114.1 | 129.3 |
| 64 / 1 / quiet | Chunks | 88.0 | 128.6 | 142.0 |
| 4096 / 1 / quiet | Single task | 543.8 | 596.8 | 654.4 |
| 4096 / 1 / quiet | Chunks | 523.9 | 577.8 | 666.0 |
| 16384 / 8 / quiet | Coordinator | 2110.0 | 2220.5 | 2415.8 |
| 16384 / 8 / quiet | Single task | 2183.1 | 2321.6 | 2713.1 |
| 16384 / 8 / quiet | Chunks | 2112.7 | 2291.7 | 2534.0 |
| 16384 / 8 / loaded | Coordinator | 2101.7 | 2230.1 | 2600.5 |
| 16384 / 8 / loaded | Single task | 2169.4 | 2357.5 | 2490.0 |
| 16384 / 8 / loaded | Chunks | 2036.6 | 2195.3 | 2293.0 |

At 64 draws, chunks/single-task P50 is 1.072 (1.056–1.101). At 4096 draws it
reverses to 0.964 (0.960–0.972). At 16384 draws it is 0.968 (0.957–0.970) quiet
and 0.946 (0.930–0.947) loaded. Loaded large-case P95 ratio is
0.937 (0.916–0.947), P99 0.924 (0.921–0.937). This demonstrates a useful-work
crossover and retained parallel benefit, but fails the preselected 10% P50/P95
target. Quiet large-case chunks also do not improve the coordinator reference
consistently. With one worker the quiet large-case chunks/single P50 ratio is
1.005 and loaded ratio 1.029, consistent with no intra-range parallel capacity.

For the large case, separate censuses counted 42 C++ requests/1,315,632 bytes
for single-task and 94/1,321,424 for chunks. These include frame preparation;
they exclude native allocator accounting, GPU memory and retained scheduler RSS.
Keep the existing measured `recording_options` threshold and explicit adapter
override. No universal new draw-count or grain default is justified by this matrix.

## Load, priority and instrumentation observations

The producer completed 3,039–3,224 verified reads per loaded four-worker resize
scenario and 2,728–2,840 for reflow, with at most 262,144 resident output bytes
and zero after drain. High-priority submission-to-body P50/P95/P99 medians were
6.4/9.4/15.6 for resize and 6.3/9.7/14.8 for reflow. Large renderer loaded-case
medians were 6.5/9.5/42.9 with four workers. One-worker 4096-draw recording had
6.5/42.3/173.9. These distributions combine arrivals across all three policies,
warmups and untimed verification; they do not isolate per-policy urgent latency,
guarantee preemption or establish a deadline. Read counts are not storage throughput.

Separate profiling pairs alternated enabled/disabled capture order. Serial menu
P50/P95/P99 changed from 10.7/11.1/12.9 with capture disabled to 14.8/21.7/33.9
enabled. Dense reflow chunks' enabled/disabled P50 ratio was 1.111
(1.095–1.121), P95 1.137 (1.052–1.266). Dense single-task results varied more;
below-one ratios in some resize runs do not establish negative instrumentation
cost. Capture changes allocation/cache behavior and OS scheduling remains
uncontrolled. A separate short trace retained 22,026 events with zero drops/errors;
the full captured processes also rejected incomplete captures. Primary decisions
use profiling-compiled-out timing and separate, uninstrumented allocation censuses.

## Historical validation and target shortfalls

Release, Debug ASan, MSVC `/analyze` and profiling-enabled Release each discovered
775 CTest checks: 774 passed, one unsupported filesystem-link capability skipped.
The access checker was enabled in Debug ASan. clang-tidy passed the 13 changed
translation units and owned benchmark headers. Four pytest schema/load checks
and 144 impact/component/format-selection/prepared-dependency checks passed.
Pinned formatting, documentation, repository checks and diff review passed.
All full comparisons verified outputs/readback and complete load retirement.

Integration, explicit overrides, representative measurement and scoped memory
checks were implemented in this comparison. The original targets were **unmet**: neither
resize/reflow nor renderer reached the recorded 10% P50/P95 improvement target.
The full UI worker paths also remained slower than the coordinator reference.
This did not establish an automatic policy or satisfy #46's original speedup
requirements. At that
point, lower parallel orchestration cost and phase attribution under #42/#43
were identified for further investigation. A fallback-only policy or fewer
allocations did not establish that the goals passed. Complete scheduler live/retained
memory, cold-I/O throughput and per-policy cancellation/urgent latency remain
outside this measurement; controlled cancellation/failure/cleanup tests establish
semantics, not latency bounds or absence of data races.

## Orchestration follow-up

The [binding, context and submission-list comparison](job_orchestration_measurements.md)
measures production changes through `bb0703a` against `970fddd`, with unchanged
consumer probes and goals. Independent-root allocation requests fall by 40% and
root-wave latency improves. Dense UI also allocates less, but neither consumer
meets the simultaneous 10% P50/P95 goal. Some P99 cases regress; the follow-up
retains those observations and six further alternating pairs rather than treating
allocation savings as acceptance. One quiet four-worker resize/chunks run reaches
2505.2 microseconds P95, above the unchanged 2.5 ms limit. These are historical
samples; the final report preserves the later collection and acceptance decision.

## Completion-wait follow-up

The [completion-wait comparison](job_completion_measurements.md) repeats the same
consumer goals after suppressing direct-task completion broadcasts that cannot
satisfy a registered wait or the idle predicate. It also supplies a local
`python -m scripts.dev.job_consumer_budget` evaluator for raw policy samples.
That evaluator checks the recorded policy timing goals only: it cannot certify
output correctness, scheduler crossover, complete memory accounting or #35's
shared acceptance. Synthetic correctness/schema tests do not enforce host timing
thresholds in ordinary CI. The
[final revision report](job_scheduler_revision_measurements.md) records the
subsequent measurements and the decision to accept the achieved gains with
the remaining performance limitations, completing all six issues.
