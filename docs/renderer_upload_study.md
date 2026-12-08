# Bounded upload batching and staging reuse

The upload path retains one lazily allocated staging ring per resource store.
Full-resource uploads can share a command list and fence through
`resource_store::upload(span<const resource_upload>, stop_token)`. The individual
buffer/texture overloads submit a batch of one. This removes per-upload native
staging allocation while preserving explicit, immediate submission and queue order.
See [resource admission and cancellation](renderer_resources.md) for the contract.

## Workload and measurements

`atlas_renderer_upload_study` uses WARP and 64 preallocated small assets: 32
256-byte buffers and 32 8x8 RGBA8 textures. Source data is fixed and reproducible.
It compares immediate individual uploads with explicit batches of 8 and 64.
All strategies use the new ring; this comparison isolates batching and does not
measure staging allocation savings against the previous implementation.

Each strategy receives four warmup iterations followed by 31 samples. Execution
order rotates each iteration. The benchmark records coordinator wall time from
the first call until the last upload returns, and completion latency from that
same start through waiting for the final fence. Reported throughput is 64 divided
by completion latency. These are CPU wall intervals, including WARP execution and
validation overhead, rather than hardware GPU timestamps or individual asset
arrival-to-ready latency. P95 uses the sorted empirical sample at floor(0.95*(N-1)).

Creation, source preparation, readback and reporting are excluded from timing.
Every strategy independently passes exact-byte readback during warmup, and all
assets are checked again before reporting. Submission counts must equal 64, 8
and 1 respectively, and the cumulative staging allocation count must remain one.
Native validation errors fail the run. `--smoke` uses three measured samples and
is registered under the `renderer` CTest label; it is a correctness gate without
a timing threshold.

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc -DATLAS_COMPONENTS=renderer
cmake --build build/windows-msvc --config Release --target atlas_renderer_upload_study
./build/windows-msvc/benchmarks/renderer_uploads/Release/atlas_renderer_upload_study.exe
```

## Local results

Measured on 2026-12-07, Windows Desktop x64, MSVC 19.44.35229 Release, using
Microsoft Basic Render Driver (WARP), with native validation active. Two full runs
completed sequentially after builds and tests stopped. The ranges below are the
minimum/maximum of the two runs' reported statistics, not confidence intervals.

| Batch size | Submissions per 64 assets | Submit median (us) | Completion median (us) | Completion P95 (us) | Assets/s |
| --- | --- | --- | --- | --- | --- |
| 1 | 64 | 1358.8–1373.4 | 1376.1–1388.1 | 1728.5–1748.3 | 46,106–46,508 |
| 8 | 8 | 350.2–350.5 | 367.3–370.7 | 440.5–589.4 | 172,646–174,244 |
| 64 | 1 | 188.4–212.5 | 239.2–252.3 | 369.2–383.9 | 253,666–267,559 |

Every run passed exact-byte, submission-count, single-staging-allocation and native
validation gates. Batch 64 delivered about 5.5–5.8 times the throughput of individual
uploads in these two runs. This supports exposing explicit grouping while leaving
batch size and arrival latency policy with the coordinator.

Local validation passed 205 tests in each of Release, ASan, clang-tidy and LLVM
coverage profiles across renderer, renderer-jobs, renderer-content, renderer-readiness
and ui-renderer. The SDK-free renderer profile passed 17 tests. Final benchmark
smokes and the adjusted mip-chain test also passed in Release, ASan and coverage;
an invalid study argument returned status 1 with its usage diagnostic.

A fresh, isolated run of the 19 resource/cancellation tests covered 97.42% of lines
and 93.94% of branches across the two new production upload translation units.
The immediate pre-submit cancellation branch and some admission boundaries remain
uncovered. These numbers do not establish race freedom. Renderer formatting,
Doxygen coverage, repository links/configuration and whitespace checks passed.

## Bounds and tradeoffs

Batching is explicit: the coordinator chooses the group and submits immediately.
There is no implicit delay, worker wait, hidden queue or background flush. Each
batch has distinct destinations, is bounded by `max_resources`, occupies one of
`max_transfers` command slots, and must fit a free contiguous ring range.
Placement padding and fragmentation can reduce usable capacity. A large batch
can therefore fail where several smaller batches interleaved with completion
would succeed. Applications retain control of retry and backpressure policy.

The ring retains `max_staging_bytes` after first use even when no upload is pending.
This exchanges predictable retained capacity for fewer native allocations. CPU
validation/layout metadata and command contexts still allocate as needed within
the configured bounds. This work does not claim allocation-free uploads.

Cancellation before submission leaves resource state, readiness, the ring cursor
and in-flight occupancy unchanged. A stop arriving during preparation is tested
with a one-shot PMR cancellation hook. Native queue gates cover partial fence
reclamation, ring wrap without overwrite, released destinations, overflow,
mixed buffer/texture snapshots and multiple aligned mip chains. Rejected batches
cover empty/duplicate/foreign/stale/depth targets and invalid payload sizes.

The measurements establish behavior for this small WARP workload. They do not
select a universal batch size or predict hardware throughput, disk streaming,
large textures, frame interference, or latency while waiting to form a batch.
