# Range policy consumer acceptance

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
