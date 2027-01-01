# Interactive UI memory audit

The [memory inventory](memory_audit.md) covers six libraries here. The largest
transient PMR cost in the generated scene occurred during content updates.
An old output held only part of that peak. The native accessibility probe
also found storage still live after a notified window's owner thread exited.

## Reproduction and accounting

Use an [initialized Windows shell](windows_development.md) with the pinned
dependencies. The reference runs used Windows x64, MSVC 19.44.35229, SDK
10.0.26100.0, Ninja Release, profiling compiled out and empty diagnostic
destinations. All inputs are fixed. Each executable runs in five fresh
processes. Native measurements require Windows integration.

```powershell
cmake -S . -B build/interactive-rel -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release `
    -DATLAS_TARGET_PLATFORM=windows -DATLAS_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON `
    "-DATLAS_COMPONENTS=ui;ui-content;input;window;accessibility;accessibility-host"
cmake --build build/interactive-rel
ctest --test-dir build/interactive-rel --no-tests=error --output-on-failure
1..5 | ForEach-Object {
    foreach ($library in 'ui_interaction','ui_content','accessibility_host') {
        & "./build/interactive-rel/benchmarks/interactive/atlas_${library}_memory_benchmark.exe"
    }
}
```

The [C++ observer](../benchmarks/jobs_diagnostics/memory_counter.cpp) records
successful replacement allocation requests, their simultaneous peak and
late frees by original allocation window. The 32-byte header, alignment
overhead, allocator caches, OS and COM internals, stacks and process commit
are excluded. PMR counters describe requests to a specific resource and
include existing live bytes when reset. Do not add PMR and C++ peaks.
Heap measurements exclude inline storage unless its enclosing object is
itself allocated in the measured window.

## Input transport and mapper

A fixed event queue occupies 14,368 bytes in place. A returned batch
occupies 14,352 bytes including room for 256 packets. The mapper has a
separate reservation. Both configurations use one enabled action and
one keyboard binding. The small limits allow two actions, two contexts,
four bindings, two devices and four controls. Event and callback limits
remain at their defaults.

| Configuration | Storage contract B | Owned C++ live and peak B | Calls / frees |
| --- | ---: | ---: | ---: |
| Small | 1,929 | 2,345 | 2 / 2 |
| Default | 328,521 | 328,937 | 2 / 2 |

The implementation added 416 bytes beyond the storage contract in both
cases. A borrowed buffer one byte short was rejected. The first and third
dispatches each deliver 256 alternating key transitions. An extra packet
in the middle batch replaces the full batch with one source reset. The
three dispatches deliver 513 raw events and 768 action callbacks with
zero observed allocations. No application callback storage is included.

## Sparse UI identities

The [UI probe](../benchmarks/interactive/ui.cpp) uses equal owner capacity
of 1,024 roots. The compact tree fills slots 0 through 31. The sparse tree
fills every slot and removes the first 992. Both retain 32 live roots.

| Slots | Owner PMR live B | Owner C++ live B | Capture PMR increase B | Capture C++ peak B |
| --- | ---: | ---: | ---: | ---: |
| Low | 278,528 | 247,461 | 13,056 | 256 |
| High | 278,528 | 255,731 | 13,056 | 256 |

The sparse owner held 8,270 additional ordinary bytes after churn. Capture
still used 408 PMR bytes per live record and one ordinary allocation.
A copied snapshot shared the same records. The 13,056 PMR bytes remained
readable after owner destruction and returned to zero on final release.

## Generated content and retained frames

The [generation workload](../benchmarks/ui_content/generation_workload.hpp)
uses two workers, one host and three nodes per cell. Both cases reserve
capacity for 256 cells and simultaneous old and new identities. After
setup, two consecutive edits change all widths or remove and reinsert all
keys. Each update keeps the previous layout and paint while preparing the
next frame. Checks compare live handles with the previous geometry to
distinguish identity reuse from replacement.

| Cells | PMR base B | Edit and synchronize peak B | Frame preparation peak B | Both outputs live B | Prior output alone B |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 16 | 686,976 | 1,600,752 | 728,536 | 694,824 | 7,848 |
| 128 | 883,200 | 1,822,064 | 1,210,584 | 945,704 | 62,504 |

The PMR columns include the shared model, tree, generation session and
UI engines. Frame preparation covers layout, paint, input and lifecycle
processing. Both edit policies had the same PMR measurements. The first
edit releases the old outputs immediately after the overlap sample. The
second destroys the scene first. The prior output alone accounts for the
difference between overlap and base in both cases. Its final release
returns PMR usage to zero.

| Cells | Edit | C++ calls / frees | Requested B | Peak B | Live at frame end B |
| ---: | --- | ---: | ---: | ---: | ---: |
| 16 | Fields | 95 / 95 | 488,671 | 481,231 | 477,831 |
| 16 | Replace | 177 / 177 | 503,078 | 490,374 | 484,359 |
| 128 | Fields | 227 / 227 | 545,883 | 503,870 | 481,607 |
| 128 | Replace | 869 / 869 | 657,209 | 575,014 | 533,831 |

The ordinary window spans both phases, including source edits and tree
transactions. At 128 cells, replacement added 642 requests and 71,144
peak bytes. All tagged requests balanced after teardown. These measurements
complement the [dense frame study](migration_costs.md#dense-frame-follow-up).

## Accessibility publications and requests

Each button has a 48-byte name and one queued invoke request. The
[publication probe](../benchmarks/interactive/accessibility_host.cpp) fills
the queue, refuses another request and rejects a publication one byte
over its text budget. The current snapshot and pending requests survive
the rejection. A valid replacement then changes the first generation.
Draining drops exactly that stale action and permits another admission.

| Buttons | Channel setup B | Publication calls / frees | Requested B | Peak B | Two versions B | Drain output B |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 16 | 608 | 56 / 56 | 15,440 | 10,152 | 10,064 | 384 |
| 256 | 6,407 | 776 / 776 | 245,957 | 161,910 | 159,902 | 6,183 |

The publication window includes constructing all three candidate vectors.
The returned action vector reserves space before revalidation. Closing
rejects further requests. An independent reader can still read the old
names after channel destruction. Its release balances the publication
window.

## Window and native accessibility host

One dedicated thread creates three hidden 320 by 240 windows in sequence.
Window creation had three requests, a 14,492-byte peak and 14,480 live
bytes. Sixteen idle poll and input drains made zero observed requests.
Each adapter attachment made three requests totaling 264 bytes. The first
window closes without notifying. The next two each notify 128 controls.

| Notification | Calls | Requested B | Peak B | Live at return B |
| --- | ---: | ---: | ---: | ---: |
| Initial publication | 130 | 15,536 | 176 | 0 |
| Same shared snapshot | 0 | 0 | 0 | 0 |
| Equal new snapshot | 129 | 7,224 | 7,224 | 0 |
| One changed name | 130 | 7,344 | 7,344 | 0 |

The [adapter](../libs/platform/windows/accessibility/adapter.cpp) skips
the same shared snapshot. An equal replacement still builds a temporary
identity map. External automation clients can keep provider references
after a change, so their final release time is observational.

**Residual ownership after disconnect.** The control window returned both
attachment and channel storage to zero. Each notified window still had
168 attachment bytes and 6,399 channel bytes live after the owner thread
joined. The [provider](../libs/platform/windows/accessibility/provider.hpp)
owns a shared endpoint with a strong channel reference. The default channel
reserves 256 requests. Closing clears pending actions and releases the
published snapshot. The weak snapshot observation expired and the window
allocation window balanced in all cases.

The 6,567 bytes per notified window were observed at join. This checkpoint
cannot establish permanent leakage, identify an external reference holder
or predict release after a longer interval. The closed channel reservation
is the largest part of this residual ownership. A separate lifetime study
can test whether disconnect can relinquish the queue without racing active
provider calls.

## Timing and regression checks

The byte counts above were stable across the five processes. Timings are
minimum / median / maximum instrumented microseconds. The notification
sample covers both notified windows in each run. The input sample covers
enqueue, drain and dispatch of all three batches. Publication includes
queue saturation, failure and replacement and excludes the final drain.

| Operation | Microseconds |
| --- | ---: |
| Small mapper | 56.3 / 57.1 / 60.5 |
| Default mapper | 35.8 / 37.0 / 47.5 |
| Low-slot capture | 4.2 / 4.4 / 6.3 |
| High-slot capture | 4.3 / 4.7 / 5.6 |
| Second 128-cell field edit and frame | 784.2 / 815.8 / 886.3 |
| Second 128-cell replacement and frame | 956.3 / 1,020.7 / 1,249.7 |
| Publication with 256 buttons | 178.7 / 184.5 / 241.9 |
| Equal new snapshot notification | 27.5 / 29.05 / 33.2 |

Fixed ordering, first-use effects and native services limit comparisons.
The small mapper runs first. Timing is observational and does not determine
admission or scheduling.

The Windows x64 Release checks with unchecked iterators use these rounded
peak ceilings for the measured cases. The fixed terms reflect the common
owner capacity. The variable terms allow growth with live content.

| Measurement | Ceiling in bytes |
| --- | --- |
| Snapshot | 480 PMR per live root and 512 ordinary per owner |
| Edit and synchronize | 1,800,000 PMR plus 2,500 per cell |
| Frame preparation | 760,000 PMR plus 5,000 per cell |
| Combined edit and frame | 550,000 ordinary plus 800 per cell |
| Prior layout and paint | 576 PMR per cell |
| Semantic publication | 736 per button across both versions |
| Window creation | Inline event queue size plus 2,048 |
| Native attachment | 512 |
| Replacement notification | 9,216 for 128 buttons |

All configurations check allocation-free dispatch and identical-snapshot
notification, stale identity rejection, snapshot ownership and cleanup.
The native probe checks window and semantic snapshot release independently
from the external lifetime of providers. These checks do not prove race
freedom or rule out allocator fragmentation.
