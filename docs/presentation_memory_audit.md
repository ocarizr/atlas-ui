# Presentation memory audit

This [memory audit](memory_audit.md) follows three ownership boundaries.
The paint adapter transforms ordered UI quads into draw packets. The image
cache shares pixels across immutable snapshots while a separate renderer
limits resident textures. Text shaping produces reusable masks, but each
visible placement still needs its own geometry.

## Reproduction

Use an [initialized Windows shell](windows_development.md) and the pinned
dependencies. The reference environment was Windows x64, MSVC 19.44.35229,
SDK 10.0.26100.0, Ninja Release, profiling compiled out and empty diagnostic
destinations. The offscreen workloads select D3D12 WARP without the debug
layer. The text probe uses DirectWrite when available.

```powershell
cmake -S . -B build/visual-rel -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release `
    -DATLAS_TARGET_PLATFORM=windows -DATLAS_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON `
    "-DATLAS_COMPONENTS=ui-renderer;ui-images;ui-text"
cmake --build build/visual-rel
ctest --test-dir build/visual-rel --no-tests=error --output-on-failure
1..5 | ForEach-Object {
    foreach ($library in 'renderer','images','text') {
        & "./build/visual-rel/benchmarks/presentation/atlas_ui_${library}_memory_benchmark.exe"
    }
}
```

Each [probe](../benchmarks/presentation) runs in five fresh processes with
fixed data and no random inputs. The [census](../benchmarks/jobs_diagnostics/memory_counter.cpp)
tags successful C++ allocation requests by measurement window. Deletes
after the window closes still count toward the original request. Each
window must end with zero live bytes and as many frees as allocations
after the relevant owners retire. The 32-byte observer header, alignment,
allocator caches, private DLL heaps and process commit are excluded.
PMR requests, logical residency and aligned resource charges are reported
separately because their scopes may overlap.

## Paint conversion and batching

The source repeats one solid one-pixel square on a 16 by 16 target.
Identical clips allow one draw. Alternating clip widths of 8 and 16 keep
the square visible but prevent adjacent batches from merging. Input quads,
device setup and pipelines are outside the census. Each shape runs three
times. The first call follows an injected vertex scratch refusal that must
leave upload count and allocation charges unchanged.

| Quads | Draws | Vertex scratch B | Calls / frees | Requested B | Peak B | Live at return B |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 1 | 13,824 | 17 / 17 | 32,743 | 32,687 | 88 |
| 64 | 64 | 13,824 | 17 / 17 | 54,493 | 54,437 | 88 |
| 1,024 | 1 | 221,184 | 17 / 17 | 493,543 | 493,487 | 88 |
| 1,024 | 1,024 | 221,184 | 17 / 17 | 845,533 | 845,477 | 88 |

The [adapter](../libs/ui_renderer/src/paint_draws.cpp) reserves six vertices
and room for a draw per input quad before merging. Vertex scratch is already
included in the C++ totals. It is released before return. Splitting the
larger case added 351,990 peak bytes with the same vertex payload. This
difference includes the generic renderer's immutable description and
recording costs. After waiting and collecting, all observed bytes were
released and resource charges returned to the target-only baseline.

## Image snapshots and eviction

Two CPU workers process four distinct keys through the streamer. A
deterministic decoder expands a one-byte memory asset into a 64 by 64
RGBA8 image to isolate the cache from [codec costs](rendering_memory_audit.md).
The first request reserves 32 KiB and shrinks to its 16 KiB vector capacity.
The other three reserve 16 KiB each. Owner polling and worker drain precede
the snapshot window.

| Checkpoint | PMR live B | Decoded charge B |
| --- | ---: | ---: |
| Empty cache with four slots | 576 | 0 |
| Four decoded keys | 66,112 | 65,536 |
| Eight snapshots | 69,184 | 65,536 |
| Keys removed, one snapshot left | 66,496 | 65,536 |
| Last snapshot dropped | 576 | 0 |
| Joined shutdown | 0 | 0 |

Each snapshot added 384 PMR bytes for four entries. The eight ordinary
owner allocations requested 512 bytes in total and peaked at 512 bytes.
Every entry aliased the original pixel object. Removing cache keys freed
the slots but the final snapshot kept the byte budget full. A new request
failed with `byte_limit` until that snapshot was dropped. The successful
retry was cancelled and released before shutdown.

On WARP the last snapshot feeds a separate coordinator. The budget allows
two 16 KiB images plus a four-byte fallback and one upload per frame.
Each submission is drained before the next. The probe first requests all
four keys, then only the last two, then none.

| Wanted keys | Logical resident B by frame | Deferred keys | Drawn resident keys |
| --- | --- | --- | --- |
| All four | 16,388 / 32,772 / 32,772 | 3 / 2 / 2 | 0 / 1 / 2 |
| Last two | 16,388 / 32,772 / 32,772 | 1 / 0 / 0 | 0 / 1 / 2 |
| None | 4 | 0 | 0 |

The aligned resource charge including target and fallback rose from
131,072 to 262,144 bytes and returned to 131,072 after eviction. Collection
respects last use. This experiment measures replacement across completed
frames and does not predict eviction latency during GPU contention.

## Text shaping, pages and geometry

The native input is `Atlas UI 0123456789 Atlas UI 0123456789` at 16 DIPs,
96 DPI with the default Segoe UI request. The three calls each produced 34
placements, 17 masks and 1,443 coverage bytes here. Each call made 59
observed requests totaling 10,275 bytes, with a 6,747-byte peak and 3,731
bytes retained by the layout. Installed fonts can change those values.
Private DirectWrite storage is outside this census.

The independent packing matrix uses 64 labels with 16 placements each.
Every label supplies a 14 by 14 grayscale mask. Identical masks reuse a
single region. Distinct masks use coverage values 1 through 64. With
gutters, 16 regions fit on each 64 by 64 page. Source layouts are outside
the packing window.

| Masks | Page limit | Calls / frees | Requested B | Peak B | Atlas live B | RGBA page B |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Identical | 1 | 134 / 134 | 78,135 | 75,575 | 75,399 | 16,384 |
| Distinct | 3 | 154 / 154 | 101,125 | 99,133 | 0 | 0 |
| Distinct | 4 | 203 / 203 | 133,164 | 130,460 | 124,740 | 65,536 |

The three-page case returns `page_limit` without publishing a partial atlas.
On both successful paths the 64 output vectors for 1,024 visible glyphs
retained 379,328 bytes while the atlas was still alive. Reusing masks saved
49,152 page bytes but did not reduce the number of emitted quads. Geometry
and packing use different windows so their separate peaks are not summed.

## Timing and regression checks

The reported byte counts were stable across five runs. The table gives
minimum / median / maximum instrumented wall time in microseconds. Paint
submission excludes the explicit wait and collection. Snapshot timing
includes checking the aliases. The warm samples use the third call.

| Operation | Microseconds |
| --- | ---: |
| 1,024 quads, one draw, warm | 164.2 / 208.0 / 214.8 |
| 1,024 quads, split draws, warm | 3,200.2 / 3,342.4 / 3,852.8 |
| Eight image snapshots | 0.9 / 1.1 / 4.0 |
| First native layout | 2,308.4 / 2,629.0 / 2,859.5 |
| Warm native layout | 31.5 / 32.3 / 35.6 |
| Pack identical masks | 53.7 / 55.5 / 57.5 |
| Pack distinct masks, four pages | 69.2 / 71.9 / 75.3 |

Fixed case order, a shared host and software rasterization limit timing
comparisons. There are no timing gates. WARP resource charges do not
establish physical GPU residency.

The Windows x64 Release checks with unchecked iterators use rounded
ceilings for these workloads. They allow headroom over the observed
peaks while catching another full copy of the dominant data.

| Window | Maximum requested bytes at once |
| --- | --- |
| Paint | 576 per source quad plus 384 per emitted draw |
| Image metadata | 112 PMR bytes per entry and 96 ordinary bytes per snapshot |
| Successful pack | Exact page payload plus 72 per placement |
| Emitted glyph quads | 416 per visible glyph |

All configurations check release and ownership. The image residency check
requires native graphics integration. No ABI-specific byte ceiling is
applied to installed font output.
