# Memory evidence by ownership boundary

[Issue #116](https://github.com/ocarizr/atlas-ui/issues/116) spans several
allocation domains. A component appearing in another component's benchmark
does not establish its own peak. The inventory covers the 33 library targets
declared under `libs` at `5801d37`. Names omit the `atlas_` prefix. Native
Windows implementations count with their owning target.

The seven stages now cover each implementation in this inventory. The last
column records remaining limits on attribution. The studies use different
workloads and lifetimes, so summing their peaks would overstate what they
establish about any one process.

| Boundary | Targets and available evidence | Attribution gaps |
| --- | --- | --- |
| Allocator and reads | `memory`, `streaming` measured [below](#retained-streaming-outputs). [File reads](streaming_file_read_study.md) and [bundle reservations](asset_bundle_compression.md) have separate studies. | Native I/O, codec heaps, allocator caches and process commit. |
| Scheduling and observation | `jobs`, `jobs_diagnostics` and `diagnostics` have [dependency, callback and diagnostics measurements](jobs_memory_audit.md), [admission measurements](job_scheduler_revision_measurements.md) and [task storage comparisons](job_task_storage_measurements.md). | Application-specific captures, native thread stacks, external sinks and allocator caches. |
| Rendering | `renderer`, `renderer_jobs`, `render_host` and `renderer_content` have [queue, decode, upload and recording measurements](rendering_memory_audit.md), [frame](renderer_frame_allocations.md) and [upload](renderer_upload_study.md) studies. | Hardware residency, private codec and driver heaps, presentation buffers and application-specific frame mixes. |
| Presentation | `ui_renderer`, `ui_images` and `ui_text` have [paint, image residency and glyph memory measurements](presentation_memory_audit.md) and [paint](ui_paint.md), [image](ui_images.md) and [text](ui_text.md) contracts. | Private font and codec heaps, physical GPU residency and application-specific mixed content. |
| Interactive UI | `ui`, `ui_content`, `input`, `window`, `accessibility` and `accessibility_host` have [interactive memory measurements](interactive_memory_audit.md), [layout](ui_layout_execution.md) and [dense frame](migration_costs.md#dense-frame-follow-up) studies. | Final release timing of disconnected native providers, private OS allocations and application-specific scenes. |
| Data and behavior | `mvvm`, `mvvm_content`, `ui_mvvm`, `scripting`, `ui_scripting`, `localization` and `catalog_validation` have [ingestion, adapter and reload measurements](data_behavior_memory_audit.md), [model](mvvm.md), [Lua](../benchmarks/scripting/domain_benchmark.cpp) and [publication](localization.md) studies. | Private XML heaps, long-running Lua collection cycles and application-specific mixes of models, scripts and locales. |
| Assets and host processes | `asset_catalog`, `asset_bundles`, `asset_crypto`, `application`, `editor_flow` and `protocol` (IPC) have [package, bootstrap, history and message measurements](host_memory_audit.md). | Private provider and codec heaps, full interactive processes, gRPC transport and concurrent preview sessions. |
| Interfaces | `result` and `windows_dependencies` are interface targets. | Attribute inline values and imported runtime costs to their consumers. |

## Retained streaming outputs

The workload isolates the [checked allocator](../libs/memory/README.md)
and the streamer's memory-backed copy path. A fresh pool and streamer share
one immutable input filled with byte 37. All reads start at offset zero.
The coordinator submits a full batch before waiting, drains the pool and
compares every result with the input. Copy splitting stays disabled. The
batch size controls simultaneous consumer ownership, independent of how
many jobs the scheduler executes concurrently.

The bound is **one requested output block per successful nonempty read**.
For width W and size B, the logical resident limit and expected checked
peak are W × B. The fixture excludes job scratch from the payload resource.
It retains the prior results through a one-byte over-budget rejection,
releases them, checks pre-cancellation and repeats the batch through
streamer and pool shutdown. All checked calls must balance after release.

The integration tests also retain a 4 KiB result while a second 4 KiB
request fails. Logical reservations peak at 8 KiB in both cases. A provider
refusal leaves checked peak at 4 KiB. Cancellation immediately after
allocation reaches 8 KiB and frees the second block before retry. The retry
must fit exactly, preserve the original bytes and survive shutdown. Releasing
both results must return quota and checked live bytes to zero.

## Reproduction

Use an [initialized Windows shell](windows_development.md) with the pinned
dependencies. The default benchmark configuration enables CTest. Build
the two streaming probes from the `memory-integration` component.

```powershell
cmake -S . -B build/audit -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release `
    -DATLAS_TARGET_PLATFORM=windows "-DATLAS_COMPONENTS=memory;memory-integration;streaming" `
    -DATLAS_PROFILING=on -DATLAS_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON
cmake --build build/audit
ctest --test-dir build/audit -L "^(memory|memory-integration|streaming)$" --no-tests=error
$bench = "./build/audit/benchmarks"
1..5 | ForEach-Object {
    & "$bench/memory_integration/atlas_streaming_memory_benchmark.exe"
    & "$bench/memory_integration/atlas_streaming_latency_benchmark.exe"
    & "$bench/memory/atlas_memory_benchmark.exe" --accounted
    & "$bench/memory/atlas_memory_benchmark.exe"
}
```

Local measurements used Windows x64, MSVC 19.44.35229, SDK 10.0.26100.0,
Release and mimalloc. Each process constructs new services per case.
With profiling compiled in, each shape runs without capture and then with
streamer capture enabled. A profiler with 16,384 events and an 8 MiB limit
is constructed outside the window. Dropped events or capture errors fail
the run. Logging stays off. With probes compiled out only the first case
per shape runs. All inputs are fixed, with no random generation.

## Output and metadata observations

The dedicated ownership executable tags replacement C++ allocations by
generation. Cold includes service construction and the first batch. Warm
starts after releasing that batch and ends with every second-batch result
held. Late frees debit the original generation. The table shows median
peaks over five processes with capture off, and the warm minimum and maximum.
The checked column counts only output bytes, excluding the immutable source.

| Read | Width | Workers | Checked peak B | Cold C++ peak B | Warm C++ peak B (range) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4 KiB | 1 | 1 | 4,096 | 5,113 | 1,848 (1,848–1,848) |
| 4 KiB | 16 | 1 | 65,536 | 27,193 | 19,152 (13,344–21,096) |
| 4 KiB | 16 | 4 | 65,536 | 23,236 | 19,136 (12,232–19,696) |
| 256 KiB | 1 | 1 | 262,144 | 5,113 | 1,848 (1,848–1,848) |
| 256 KiB | 16 | 1 | 4,194,304 | 27,193 | 23,928 (23,928–23,928) |
| 256 KiB | 16 | 4 | 4,194,304 | 28,524 | 23,744 (21,056–23,944) |

Across both capture modes, startup C++ live/peak bytes were 3,265/3,913
with one worker and 4,276/4,924 with four. Each warm read generated 12
C++ requests totaling 1,848 bytes, with 240 bytes still live per held
result. Releasing consumers returned the warm generation to zero. The
rejected admission peaked at 608 C++ bytes and the pre-cancelled read at
1,504 bytes including stop state. Both returned to zero without requesting
a checked block. Both cold and warm generations had zero live bytes after
destruction. At width 16 the second batch ended with 32 checked acquisitions
and 16 frees. The third batch ended with 48 of each after shutdown and release.

The C++ view includes intercepted scheduler and shared ownership requests.
It excludes the observer's 32-byte header per request, padding and unobserved
CRT, DLL and native paths. Do not sum it with checked bytes. In particular,
the source vector may allocate through a separate runtime path. These
observations do not measure RSS, committed pages or fragmentation. The tests
enforce the workload-derived payload bounds, leaving scheduling-dependent
metadata peaks and timings as observations.

## Batch latency

A separate executable omits the replacement allocator and disables checked
statistics. Five warmups precede 100 timed batches. Timing covers submission,
copy, delivery, ticket consumption and pool idle, excluding verification and
consumer release. Values are medians of five nearest-rank process percentiles
in microseconds. Each column reports p50 / p95 / p99.

| Read | Width | Workers | Capture off | Capture on |
| ---: | ---: | ---: | ---: | ---: |
| 4 KiB | 1 | 1 | 3.8 / 11.3 / 16.1 | 4.2 / 11.6 / 17.9 |
| 4 KiB | 16 | 1 | 29.1 / 37.3 / 68.4 | 35.0 / 54.3 / 87.7 |
| 4 KiB | 16 | 4 | 45.5 / 62.7 / 71.8 | 48.1 / 64.0 / 82.8 |
| 256 KiB | 1 | 1 | 21.2 / 27.6 / 40.2 | 21.7 / 30.6 / 32.8 |
| 256 KiB | 16 | 1 | 195.8 / 265.8 / 328.6 | 201.0 / 258.3 / 290.3 |
| 256 KiB | 16 | 4 | 77.8 / 149.6 / 166.9 | 81.5 / 155.1 / 204.2 |

At equal depth four workers reduced the observed 256 KiB batch median and
increased the 4 KiB median. The checked peak depended on retained depth
and payload size in both cases. Capture order was fixed and the host was
shared. These results alone do not justify a change in scheduling policy.

## Checked allocation cost

The [allocator probe](../libs/memory/README.md#observation-and-performance)
touches only the first and last bytes. Two warmup batches and five samples of
64 batches each produce 5,152 allocation/free pairs per size. The table
reports the median of five process medians in ns per pair. Each size ended
with zero checked live bytes. The largest cumulative count was 20,608 pairs.

| Block | Peak B | Mimalloc counters off | Mimalloc counters on |
| ---: | ---: | ---: | ---: |
| 64 B | 1,024 | 12.4 | 29.6 |
| 4 KiB | 65,536 | 30.4 | 46.6 |
| 64 KiB | 1,048,576 | 55.9 | 70.1 |
| 4 MiB | 67,108,864 | 273.1 | 288.4 |

Counters added roughly 14–17 ns per pair in this single-threaded probe.
The asset workload therefore keeps them outside the latency process.
ASan exercises the system backend separately and cannot validate mimalloc
internals or detect all races.
