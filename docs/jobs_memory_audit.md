# Job and diagnostics memory audit

This [memory audit](memory_audit.md) measures scheduling, result retention
and optional diagnostics separately. It extends the [fixed-label admission
study](job_scheduler_revision_measurements.md#fixed-label-requested-memory).
All byte counts are requested sizes observed through replacement C++ allocation
operators in a dedicated executable. Each delete debits its original generation,
even after capture stops. The observer's 32-byte header, alignment padding,
allocator caches, thread stacks, unobserved CRT and DLL requests, PMR scratch
and process commit are outside the figures. Peaks from different generations
occur at different times and must not be added.

## Reproduce

Use an [initialized Windows shell](windows_development.md) with the pinned
dependencies. Local runs used Windows x64, MSVC 19.44.35229, Windows SDK
10.0.26100.0, Ninja Release, profiling compiled in and the access checker off.

```powershell
cmake -S . -B build/diag-rel -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release `
    -DATLAS_TARGET_PLATFORM=windows "-DATLAS_COMPONENTS=jobs;diagnostics;jobs-diagnostics" `
    -DATLAS_PROFILING=on -DATLAS_BUILD_BENCHMARKS=ON -DBUILD_TESTING=ON
cmake --build build/diag-rel
ctest --test-dir build/diag-rel --no-tests=error --output-on-failure
$bin = "./build/diag-rel/benchmarks/jobs_diagnostics"
1..5 | ForEach-Object {
    & "$bin/atlas_jobs_ownership_benchmark.exe"
    & "$bin/atlas_jobs_latency_benchmark.exe"
    & "$bin/atlas_jobs_memory_benchmark.exe"
    & "$bin/atlas_jobs_ownership_benchmark.exe" --backlog
}
```

Five fresh processes per probe used fixed inputs and short labels. No random
generation is involved. Builds with terminal profiling compiled out omit the
profile and combined cases. The integration test still checks log delivery
and verifies the disabled capture stays empty.

## Capacity, work and client results

The existing saturation probe holds one task per worker and fills every
remaining slot with an independent root. Across 64 and 1,024 records, one
and four workers and three recovery waves per pool, each admitted root
used three requests, 776 bytes at saturation and 640 terminal bytes. At
1,024 records the task peak was 794,624 bytes, with 655,360 bytes retained
until clients released results. The warmed pool separately retained 1,793
bytes for one worker or 2,804 for four at either capacity. A higher record
limit did not reserve a full array of task objects. Each wave rejected
1,024 additional submissions without additional Release requests and
drained to zero task bytes and records.

The new probe uses four workers and a diamond with one root, W leaves and
one join. The root signals a checkpoint and waits until all work is admitted.
One task is running, W + 1 are waiting and the ready queue is empty.
W + 2 nodes and 2W edges consume exactly 3W + 2 admission records.
The coordinator releases the root, drains work and terminal observations,
checks the leaf sum and retains every result until the terminal snapshot.
Both the first and repeated wave must return all records. The graph builder
is constructed inside each wave and destroyed before the pending checkpoint.

| Leaves | Path | Warm calls / frees | Requested B | Peak B | Pending B | Terminal B |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 8 | Direct | 78 / 78 | 9,656 | 9,400 | 8,912 | 6,400 |
| 8 | Owned | 86 / 86 | 11,960 | 11,704 | 11,216 | 6,400 |
| 8 | Callbacks | 86 / 86 | 9,848 | 9,592 | 9,104 | 6,592 |
| 8 | Graph | 48 / 48 | 7,952 | 4,824 | 2,928 | 1,568 |
| 64 | Direct | 533 / 533 | 67,688 | 65,528 | 60,432 | 42,240 |
| 64 | Owned | 597 / 597 | 86,120 | 83,960 | 78,864 | 42,240 |
| 64 | Callbacks | 597 / 597 | 69,224 | 67,064 | 61,968 | 43,776 |
| 64 | Graph | 227 / 227 | 55,828 | 31,430 | 17,751 | 8,775 |

The table was identical across the five runs. Direct leaves borrow a pointer.
Adding a 256-byte array to each explicit input costs one more request and
288 live bytes per leaf before execution. The difference vanishes at
completion. Origin-affine completion callbacks retain an additional 24
bytes per leaf through the terminal checkpoint. The graph retains a single
sealed execution. Its lower footprint here does not imply interchangeable
affinity, cancellation or result semantics.

Warm task bytes reached zero after handle release. On first callback use
the origin thread retained 312 bytes beyond the pool lifetime. A weak
scheduler reference also kept 984 setup bytes allocated. The
[mailbox registry](../libs/jobs/src/callback_mailbox.cpp) removes expired
entries on lookup or thread exit. Each case runs on a fresh origin thread
and requires balanced calls and frees and zero live bytes after joining it.

The highest measured peak per record was 11,704 / 26 = 450.2 bytes rounded.
The unchecked Windows x64 Release guard rounds up to 512 bytes per record
for these short-label diamonds, allowing about 14% headroom at the tightest
case. It checks both waves, including temporary graph construction.
Independent roots have fewer edges per node and a separate baseline.
This guard does not set a scheduler limit on arbitrary user data.

## Terminal observation and trace export

Only the direct path changes destinations. The logger uses synchronous
debug delivery to a sink that accepts formatted records without retaining
them. Capture reserves two events and 64 label bytes per node. Each wave
checks exact delivery, zero errors and drops, then clears capture for reuse.
The following observations use 64 leaves and 66 total tasks.

| Destination | Setup live B | Warm calls | Warm requested B | Warm peak B | Retained label B |
| --- | ---: | ---: | ---: | ---: | ---: |
| None | 2,788 | 533 | 67,688 | 65,528 | 0 |
| Log | 3,412 | 599 | 78,017 | 65,528 | 0 |
| Profile | 29,452 | 533 | 67,688 | 65,528 | 2,970 |
| Both | 30,004 | 599 | 78,017 | 65,528 | 2,970 |

Logging retained 272 bytes on first category registration until teardown.
Profiling shifted storage into setup. Clearing resets usage while retaining
capacity. Exporting the second profile-only wave to an in-memory stream
produced a median 30,159-byte Chrome trace and a separate median peak of
107,574 bytes including stream growth. At eight leaves the corresponding
values were 4,600 and 24,711 bytes. Export allocations balanced after stream
destruction. These figures exclude storage or transport to disk.

## Asynchronous logging under pressure

The backend holds one initial record in a controlled sink. A fresh allocation
window covers two fills of the same ring, including each replacement
allocated before the oldest record is evicted. Setup excludes the caller's
text, sink, initial message and first category registration.

| Slots | Text B | Setup live B | Full and replaced live B | Queue peak B |
| ---: | ---: | ---: | ---: | ---: |
| 8 | 32 | 1,152 | 1,344 | 1,512 |
| 8 | 1,024 | 1,152 | 9,280 | 10,440 |
| 128 | 32 | 10,752 | 21,504 | 21,672 |
| 128 | 1,024 | 10,752 | 148,480 | 149,640 |

The fixed ring grew by 80 bytes per slot. With category `audit`, each
queued allocation requested text length plus 136 bytes. The regression
check allows one replacement above the full live extent, requires one
ring's worth of drops and verifies all surviving messages plus the initial
record are written. No queued bytes remain after flush.

## Latency and failure checks

The latency executable uses unrestricted roots and no allocation interception.
Five warmups precede 100 measured waves. Timing covers submission, execution,
terminal observation, idle and result release. It excludes setup, validation,
capture clearing and export. Values are medians of five process-level
nearest-rank p50 / p95 / p99 in microseconds.

| Path | 8 leaves | 64 leaves |
| --- | ---: | ---: |
| Direct | 30.7 / 47.0 / 110.5 | 174.4 / 246.9 / 312.8 |
| Owned | 31.7 / 45.2 / 59.3 | 188.8 / 226.2 / 308.9 |
| Callbacks | 22.5 / 31.9 / 39.2 | 83.3 / 107.1 / 128.7 |
| Graph | 19.8 / 27.6 / 32.9 | 55.0 / 75.4 / 98.6 |
| Log | 34.4 / 47.6 / 74.4 | 184.6 / 230.3 / 322.9 |
| Profile | 33.4 / 43.2 / 48.3 | 191.7 / 249.1 / 297.6 |
| Both | 33.0 / 46.2 / 109.6 | 186.5 / 231.8 / 248.6 |

The host was shared and case order fixed. Tail variation and the tiny leaf
bodies limit performance conclusions. No timing gates or scheduling changes
follow from these observations.

The observer retention test cancels before execution, fills a one-record
pool and verifies refusal until the retained result is released. A retry
overflows the two-event trace without losing log delivery. Clearing permits
another capture. The jobs storage failure suites separately inject refusal
during preparation. ASan and deterministic lifetime checks do not establish
race freedom or allocator fragmentation behavior.
