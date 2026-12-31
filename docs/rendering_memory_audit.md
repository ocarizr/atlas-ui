# Rendering memory audit

The [memory inventory](memory_audit.md) separates three lifetimes. A queued
CPU plan can outlive the producer. A recording job must finish before the
coordinator submits its command list. An upload can retain staging after
its owner has discarded the decoded pixels.

## Reproduction and scope

Run in an [initialized Windows shell](windows_development.md) with the pinned
dependencies. The measurements used Windows x64, MSVC 19.44.35229, SDK
10.0.26100.0, Ninja Release, profiling compiled out, default empty diagnostic
destinations and D3D12 WARP with the debug layer disabled.

```powershell
cmake -S . -B build/render-rel -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release `
    -DATLAS_TARGET_PLATFORM=windows -DATLAS_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON `
    "-DATLAS_COMPONENTS=renderer;renderer-jobs;renderer-content;render-host;renderer-readiness"
cmake --build build/render-rel
ctest --test-dir build/render-rel --no-tests=error --output-on-failure
$exe = "./build/render-rel/benchmarks/renderer/atlas_rendering_memory_benchmark.exe"
1..5 | ForEach-Object {
    & $exe
    & $exe --warp
}
```

Five fresh processes per mode used deterministic inputs in the order below.
The CPU-only mode needs no window or adapter. The WARP mode prints separate
CSV sections for content, recording and device PMR. Byte counts describe
different scopes and should not be added together.

- The [allocation census](../benchmarks/jobs_diagnostics/memory_counter.cpp)
  observes successful replacement C++ allocation requests. A later delete
  still debits its original window. The observer header, alignment overhead,
  allocator caches, native threads and private DLL allocations are excluded.
- PMR probes count the requested sizes for specific resources. They can
  overlap other instrumentation depending on how the upstream allocates.
- Resource statistics report aligned charges, ring occupancy and device-wide
  D3D12MA block reservations. These are independent from physical residency,
  process commit and driver-private heaps. WARP does not measure hardware VRAM.

## Render host and immutable frames

The producer prepares one source pass with 1,024 draws outside the census.
The consumer holds its first frame at a semaphore while the producer fills
the ring. Each submission either rebuilds the plan or shares the first
immutable owner. The producer drops its copy, samples live storage, then
tries one more independent plan and releases it after refusal.

| Slots | Plan ownership | Setup live B | Full live B | Peak with refusal B | Calls / frees | Requested B |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | Independent | 408 | 541,134 | 811,701 | 12 / 12 | 811,701 |
| 1 | Shared | 408 | 270,567 | 541,134 | 8 / 8 | 541,134 |
| 8 | Independent | 744 | 2,435,103 | 2,705,670 | 40 / 40 | 2,705,670 |
| 8 | Shared | 744 | 270,567 | 541,134 | 8 / 8 | 541,134 |

Setup includes the loop and handler and is measured separately. The
difference was 48 bytes per queue slot. Each independently owned plan
cost 270,567 bytes including the enclosing shared owner. Eight queued
copies plus one executing plan retained nine times the shared footprint.
Sharing applies only when the full description is unchanged. The probe
does not measure the CPU cost of reference-count operations.

The test scales the full-queue expectation from the first plan, allows
one extra plan during refusal and requires immediate recovery to the full
level. FIFO drain and join must release every plan. Loop destruction must
balance setup allocations too.

## Renderer content and upload retirement

A generated 24-bit BMP has four-byte-aligned source rows. Its caller-owned
buffer is outside the census. The [WIC decoder](../libs/platform/windows/renderer_content/image_decoder.cpp)
copies the input for a mutable stream. The copy overlaps the tight RGBA8
output during conversion. The ordinary allocation window covers decode
only, while its frees are observed through binding or cancellation.

| Side | Encoded B | C++ requested and peak B | C++ live after decode B | Pixel PMR B | Texture charge B | Staging B, success / cancel |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 65 | 12,794 | 12,905 | 72 | 16,900 | 65,536 | 33,028 / 33,280 |
| 512 | 786,486 | 786,597 | 72 | 1,048,576 | 1,048,576 | 1,048,828 / 1,048,576 |

Both sizes used two ordinary requests and two frees. The pixel resource
received one payload request in Release. The test measures an empty image
separately to account for checked iterator storage (16 bytes in MSVC Debug).
Before each successful decode it checks both a four-byte output limit and
a provider refusing the exact payload. Neither path can publish an image,
retain temporary allocations or fall back to the trusted PMR.

The upload owner becomes the sole pixel owner. On success the coordinator
waits for idle and acquires the binding. On cancellation it invalidates the
binding immediately. Both paths release CPU pixels before owner destruction.
Cancellation left one retired texture and the full staging range in the
observed snapshots. Completion timing can vary. The test requires zero
live and retired handles, descriptors, aligned charges, staging and pending
transfers after waiting and collecting.

The same 16 MiB ring served all four uploads with one allocation. Placement
can add up to 511 bytes to a footprint with 256-byte row alignment. The
check uses that upper bound for one mip. Device-wide block reservations
were 40 MiB at each sampled upload, including allocator capacity. A drained
ring retains capacity for reuse.

## Renderer and recording jobs

The [recording workload](../benchmarks/renderer/recording_workload.hpp)
reuses one pipeline, triangle, 4 by 4 target and immutable 4,096-draw plan
with eight ordered passes. Each pair submits twice without an explicit
intervening wait. The coordinator then waits on the second token and
collects. Two slots permit overlap but do not guarantee the first frame
is still executing. The four-worker pool exists in both modes. The second
mode explicitly permits software parallel recording at 1,024 draws per
batch. Both modes repeat once on the same device.

| Mode | Lists per frame | Pair calls / frees | Pair requested B | Peak B | Live after submit / collect B |
| --- | ---: | ---: | ---: | ---: | ---: |
| Sequential | 1 | 44 / 44 | 661,776 | 330,416 | 0 / 0 |
| Four worker batches | 4 | 112 / 112 | 670,592 | 335,104 | 0 / 0 |

The first and repeated pairs had the same allocation counts and peaks.
Worker recording added 4,688 peak bytes for this input. The difference
includes extra command lists and dispatch work. It cannot be attributed
solely to job metadata. Across the entire WARP mode the device PMR recorded
30 requests, a 33,328-byte peak and zero bytes after destruction.

The allocation figures above were identical across five processes. Pair
submission times below include the census and exclude the explicit wait
and collection. Values are minimum / median / maximum in milliseconds.

| Mode | First pair | Repeated pair |
| --- | ---: | ---: |
| Sequential | 26.92 / 29.85 / 31.01 | 28.53 / 31.44 / 33.13 |
| Four worker batches | 31.38 / 32.11 / 34.32 | 30.95 / 31.19 / 34.42 |

The fixed order, shared host and software adapter limit timing conclusions.
These samples do not justify changing the default recording policy.

The largest peak was 81.8125 bytes per draw in one frame. The Windows x64
Release check with unchecked iterators allows 96 bytes per draw (393,216
bytes for this pair, about 17% headroom). It requires no retained submission
bytes after collection. All configurations check that jobs give back
admission records and allocations balance after shutdown. This budget
applies only to the stated workload and excludes setup and the source plan.

See also the [snapshot allocation study](renderer_frame_allocations.md)
and the [upload study](renderer_upload_study.md) for broader input matrices.
