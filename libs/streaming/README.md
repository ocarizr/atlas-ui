# Atlas streaming

`atlas::streaming` is the exclusive running-application storage boundary. Consumers
request logical asset ranges and receive immutable owned bytes or an acquisition
failure. Typed mounts support memory, registered loose files and asset bundles.

Use `try_read` for checked admission or `try_read_full` for whole mounted
assets. A refused request returns an `admission_errc` without publishing
work, retaining a reservation or invoking the completion. An accepted
request supplies a ticket. Observe acquisition and delivery separately
through its `wait()` or `poll()` outcome. The direct-ticket methods retain
the cause in an immediate `not_admitted` outcome. Check `refusal` before retrying.
Use `valid()` to check initialization and `catalog_streamer::mount_error()` for a
rejected mount. A rejected mount starts no persistent I/O worker.

```cpp
atlas::jobs::job_system pool{4};
auto source = std::make_shared<const atlas::streaming::asset_bytes>(
    atlas::streaming::asset_bytes{1, 2, 3, 4});
atlas::streaming::asset_streamer streamer{
    pool, {{"menu", atlas::streaming::memory_asset{source}}}};

auto admitted = streamer.try_read({"menu", 1, 2}, [](atlas::streaming::read_result result)
{
    // Consume the immutable bytes or inspect read_failure::code on this CPU job.
    // Do not wait on storage, another job, or this streamer's shutdown.
});
if (const auto* ticket = admitted.value_if())
{
    const auto outcome = ticket->wait(); // Coordinator-only observation.
    if (outcome.delivered() && !outcome.failure)
    {
        // The callback handled a complete range.
    }
}
else
{
    // Inspect *admitted.error_if() before deciding whether to retry.
}
streamer.shutdown();
```

## Read tickets

Create and drain the streamer on the same coordinator. Stop external producers
before destruction and keep the shared pool alive through shutdown. Producers can
call `read` concurrently, including from CPU jobs. A refused direct ticket is ready and has no asynchronous state. Each accepted operation returns a move-only
`read_ticket`. Dropping it leaves the operation and any registered notification alive.

`read_result` gives the consumer a shared immutable buffer or a `read_failure`.
The ticket records acquisition and delivery independently. The table shows one
isolated request, with final byte counts after internal cleanup. Each accepted
operation increments `pending` at admission and decrements it before publication.
Every row ends with zero pending requests and zero bundle temporary bytes.

| Event | Consumer calls | Coordinator observation | Completed / failed increments | Resident bytes |
| --- | ---: | --- | ---: | ---: |
| Invalid request, budget refusal or closed admission | 0 | Synchronous rejection | 0 / 0 | 0 |
| Stale expected revision | 0 | Immediate `stale_revision` refusal | 0 / 0 | 0 |
| Complete range | 1 | `delivered`, no acquisition failure | 1 / 0 | Bytes still held by the consumer |
| Missing source, I/O error or damaged payload | 1 | `delivered` with the acquisition code | 1 / 1 | 0 |
| Changed registered generation | 1 | `delivered` with `source_changed` | 1 / 1 | 0 |
| Stop observed before delivery | 1 | `delivered` with `cancelled` | 1 / 1 | 0 |
| Stop after successful delivery began | 1 | Original delivery outcome | 1 / 0 | Bytes still held by the consumer |
| Callback reports failure | 1 | `callback_failed`, preserving any acquisition code | 1 / 1 | Bytes still held by the consumer |
| Ready dispatch rejected | 0 | `dispatch_rejected` with any known acquisition error | 1 / 1 | 0 |

Consumers may return `void` or return `jobs::job_result` from a `noexcept` callback.
The latter preserves its numeric cause in `delivery_error`. Callbacks must return failures explicitly. The streamer releases callback captures before signaling.
Capture owned state when the caller can disappear before completion. A coordinator
borrowing local state must check `jobs::is_coordinator_thread()` before submission
and keep the state alive through completion.

- `ready()` and `poll()` observe completion from any thread. An empty or pending
  ticket has no snapshot. Completed snapshots own neither the bytes nor a mount.
- `then(observer)` registers one nonblocking `noexcept` observer of `read_outcome`.
  A registered observer runs outside internal locks on the publishing thread,
  which can be the storage thread on dispatch rejection. Late registration invokes
  it inline. Empty, invalid and duplicate registrations return false. Ticket
  readiness publishes consumer effects before the notification runs. Shutdown
  drains notifications registered before publication. A late observer belongs
  to its registering caller.
- `wait()` returns a repeatable snapshot. `wait_for(timeout)` reports readiness.
  Both reject calls by workers, job callbacks and observers, even for a ready
  ticket. Maintain a single owner when moving, consuming or destroying the ticket.
- `get()` consumes the coordinator's ticket and returns the same outcome as
  `wait()`. On a worker or observer both operations report `wrong_thread`
  without consuming the ticket. `wait_for` returns false there. Delivery refusal
  preserves the scheduler reason. A callback that reports a failure retains
  its numeric detail. Acquisition errors carry a `read_errc` and an optional
  backend status in `read_failure::detail`.
- `read_for_setup` returns a checked result. It rejects workers before submission,
  retains the resident charge with successful bytes and reports a missing asset
  separately from refused admission or failed delivery.

Shutdown closes admission, joins storage and drains accepted deliveries.
Retained buffers stay valid. Use `catalog_streamer::accepts(stamp)` on the current
mount before publication, even when the old ticket succeeded.

## Jobs and cancellation

The shared pool's [job record limit](../../docs/job_admission.md) is independent
of streamer request and output-byte quotas. A rejected root yields
`dispatch_rejected` and releases its reservation. A memory-copy root that runs
out of child capacity joins the accepted copies and delivers `capacity_exceeded`
without publishing partial bytes. Scheduler records can outlive ticket readiness
until pool draining and release of retained job owners.

The implementation uses the current `job_dispatcher` and executor-created
`job_context`, explicit retained payloads and capture-free job functions. It creates
no CPU pool. Each read dispatches one ready root; file acquisition takes place on
one persistent dedicated I/O thread. Callbacks remain worker-delivered, not
origin-thread completion listeners. Their work inherits the selected CPU priority.
Calling `read` from another job does not attach the storage request as that job's
child: it creates independent asynchronous work with explicit ownership. Only the
internal copy chunks are attached to their streamer acquisition parent. Existing
job observers/traces see the `stream.read` and `stream.copy` labels in the `streaming`
category without adding a diagnostics dependency or automatic telemetry transport.

Small copies, single-worker pools and visibly busy pools use one copy in the ready
job. Larger memory copies can spawn disjoint children when the pool is otherwise
idle. Grain is rounded to 64-byte boundaries and enlarged to cap children by the
worker count. `parallel_copy_threshold` defaults to zero (no intra-read split).
Set a measured nonzero threshold to enable the adaptive path; grain defaults to
256 KiB. Independent reads remain concurrent CPU jobs even with splitting disabled.
This is a configurable admission heuristic, not online autotuning or a claim that
parallel memcpy always wins. Concurrent assets already distribute work across roots;
extra children are avoided when other work is observed. Submission/load observations
can race with new unrelated work without affecting output correctness.

A local Release hot-memory probe with four workers, five warmups and thirty measured
reads per configuration observed these coordinator round-trip medians in microseconds:

| Bytes | Serial configuration | Opt-in split from 1 MiB |
| --- | ---: | ---: |
| 16 KiB | 10.8 | 9.0 (serial path) |
| 256 KiB | 22.8 | 22.1 (serial path) |
| 1 MiB | 292.7 | 282.5 |
| 4 MiB | 1132.6 | 1246.1 |

This probe includes fresh output allocation/initialization, copy, callback and ticket
notification; it is not a disk benchmark, a hardware-independent baseline or a
statistical speedup claim. The observed 4 MiB regression motivates the conservative
default. Calibrate on representative assets and hardware before enabling splitting.

`read_options` selects weighted CPU priority (background by default) and an optional
`std::stop_token`. Cancellation is checked before acquisition, by memory-copy
chunks and before callback delivery. A cancelled read delivers `read_errc::cancelled`.
Required completion and cleanup jobs receive no scheduler cancellation token. Queued cancelled file reads retire without
opening storage, even while all native slots are occupied. Active Windows reads
receive `CancelIoEx` on their specific `OVERLAPPED`; cancellation is best-effort and
can race with successful completion. The buffer, handle and native request remain
alive until the completion packet is consumed. A synchronous `ReadFile` success
also requires its packet; it is never delivered twice. Cancellation does not undo
callbacks that already started. Submission stays FIFO, but independent reads may
complete out of order. CPU priority does not reorder or preempt disk I/O.

Shutdown drains by default rather than requesting cancellation. Request stop on
the relevant caller-owned stop sources before shutdown when aborting work is desired.
Neither cancellation nor shutdown promises a hard deadline: native ownership must
be drained even if a device is slow or an OS cancellation call fails.

## Memory ownership and allocation

`asset_bytes` is `std::pmr::vector<std::uint8_t>`. Consumers must use matching
headers and binaries; allocator ownership is part of the buffer contract.

The optional `buffer_provider` after `streamer_limits` accepts a retained
thread-safe allocator with nonthrowing `try_acquire` and `release` methods.
The default uses aligned nonthrowing system allocation. Each payload reserves
its exact bytes at 64-byte alignment before constructing a vector. A refusal
reports `out_of_memory`. Every retained output pins its provider and reservation.
Weak result observers do not retain byte reservations after the last strong owner
releases the buffer. An injected resource that itself borrows an upstream resource
must keep that upstream chain valid for its own lifetime.

The composition root can supply [Atlas memory](../memory/README.md), sharing the
same application-selected PMR backend with job scratch and other allocating consumers.
Streaming does not depend directly on mimalloc or change global allocator state.

Buffers may safely outlive the streamer. A source supplied as a `memory_asset` has
its own allocation ownership: keep its allocator alive and never mutate backing
bytes through another alias.

```cpp
auto buffers = std::make_shared<std::pmr::synchronized_pool_resource>();
atlas::streaming::streamer_limits limits;
limits.max_resident_bytes = 32 * 1024 * 1024;
atlas::streaming::asset_streamer streamer{pool, catalog, limits, buffers};
```

Do not call `release()` on an injected pool while live buffers use it. A raw
unsynchronized/monotonic resource is unsuitable for concurrent arbitrary-lifetime
streaming buffers without an external lifetime/synchronization strategy.

Limits default to 4 MiB per request, 32 accepted requests, four active file reads
(`max_io_requests`) and 64 MiB of reserved or
retained **requested output bytes**. Admission rejects exhausted quotas without
dispatching callbacks or opening files. Invalid ranges and allocation failures
release reservations during delivery cleanup. Releasing an operation does not
release bytes retained by a consumer. Drop its last result reference to unload those
bytes; no implicit cache retains them.

The byte quota excludes source buffers, catalog/request metadata, shared-pointer
control blocks, job state, STL iterator proxies, alignment padding, upstream pool
retention and OS caches. It is not a bound on total process working set or physical
heap reservations. `statistics()` exposes pending/retained/peak byte and copy-path
counters plus completed/failed deliveries. `io_in_flight` and `peak_io_in_flight`
observe storage slots including metadata/submission. Native cancellation counters
report API attempts, `ERROR_NOT_FOUND` completion races and other API errors;
attempts do not mean confirmed aborted transfers. Counters are observational rather than
one globally atomic snapshot. Failed counts each accepted operation with an
acquisition, cancellation, callback or dispatch failure once. It excludes reads
rejected before admission.

Fragmentation is a valid allocator/lifetime concern. The streamer controls admission,
buffer ownership, granularity and release timing; reusable pools/arenas/slabs belong
to an allocator policy. This increment provides the integration seam, not a new
general allocator or a guarantee of zero fragmentation. It affects payload storage,
not every metadata allocation in the library. Jobs already expose a separate PMR
upstream for task scratch; scratch lifetimes differ from retained streaming output.

## Platforms and next increments

`ATLAS_TARGET_PLATFORM=windows` selects the current target. The CMake cache enumerates
`linux`, `macos`, `android`, `ios`, `xbox`, `playstation` and `switch` as reserved names;
they fail explicitly until platform support exists. Xbox is not silently treated
as Windows Desktop. Root project support remains Windows-only; the APIs and job
library retain platform-neutral types and the jobs standalone build stays independent.

With `ATLAS_BUILD_WINDOWS_INTEGRATION=ON`, CMake compiles only the native implementation
under `libs/platform/windows/streaming/`. The SDK-free profile selects the standard
implementation under `libs/streaming/src/platform/standard/`. Both implement the same
private interface and run the same behavioral tests. Neither exposes SDK types in
public headers. The native implementation uses overlapped reads and an IOCP pump
on one persistent I/O owner. It fills at most `max_io_requests` slots without
blocking CPU workers on disk. Opening files, querying metadata and allocating output
still occur on the storage owner; they are not themselves fully asynchronous.
The SDK-free reference remains serial and cannot interrupt a blocked OS read.

Each active native read owns one file handle, closed after its terminal packet.
Live-path registrations follow replacements. Typed mounts and explicit
`file_snapshot` registrations verify the captured source generation on each
read. Version checks and cancellation retire through the same completion path.
See [source generations](../../docs/streaming.md#source-generations).
Large native transfers split into DWORD-sized chunks, with exact-range validation
and 64-bit offsets. Short reads fail without publishing partial data. If the port
fails, the owner cancels and drains every pending native operation before releasing
its storage. Queued and later file requests receive the retained backend failure;
memory sources remain usable. A bounded wait watchdog covers failed wake posts.

Further work includes storage priority,
cache/prefetch policy, handle reuse, storage timing/telemetry adapters and a
workload-specific performance gate. Bounded concurrency is not a measured disk
speedup claim; tune the cap on representative devices and assets.

Construct a `catalog_streamer` with a `bundle_mount` to read an existing
[plain 1.0 or compressed 1.1 package](../../docs/asset_bundles.md) on the coordinator. The mount
checks the manifest and member headers and captures each file generation before
publication. Typed reads use the same ID, revision and logical offset as raw
sources. The streamer acquires one intersecting stored chunk per logical read at
a time. A shared temporary byte limit bounds those transfers, intermediate frames,
decoded chunks and codec workspace. The resident limit covers the assembled result
and any retained outputs. Zstandard decoding runs in the shared ready CPU job
after storage completion. Inspect `catalog_streamer::statistics()` for temporary
and resident high-water reservations and `bundle.decompress` in profiling traces.

`catalog_streamer::try_metadata(reference)` looks up the logical length and publication
stamp in the immutable mounted catalog. It uses no payload allocation, read slot
or filesystem access. Missing IDs and type mismatches report separate catalog errors.

Use `read_full({reference, max_bytes, expected_revision}, completion, options)`
to acquire one complete logical asset without supplying its encoded length. The
ceiling is inclusive, so zero admits only an empty asset. An omitted revision
accepts the mounted revision. Exceeding the caller ceiling or the streamer's
per-read ceiling reports `read_limit` before I/O or callback dispatch.
Request, resident and bundle temporary limits still apply. Exact-range and full
reads share cancellation, ready callbacks and the publication stamp checked by
`accepts` on the current mount.

## Validation and remaining gates

The shared contract suite runs against native and SDK-free implementations.
Controlled pending-storage tests verify the actual concurrency cap, CPU-worker
availability and prompt queued cancellation without arbitrary sleeps. Native-call
tests control completion packets independently of `ReadFile` return values and
cover cancellation races/errors, deferred acknowledgment, short reads, high offsets,
chunk reuse, submission failures and fatal-port/destruction draining. Real loose-file
and streamed Opus tests exercise the production adapter as well.

Run Release, ASan, MSVC analysis, clang-tidy and SDK-free profiles alongside Debug.
Coverage/access checks do not prove race freedom, bounded device latency or absence
of fragmentation; native Windows ThreadSanitizer remains unavailable. Controlled
tests establish ownership correctness without claiming a disk-performance baseline.

To run the native contract suite after configuring the development environment:

```powershell
cmake --build --preset windows-debug --target atlas_streaming_tests
ctest --test-dir build/windows-msvc -C Debug -L streaming --output-on-failure --no-tests=error
```

References: [C++ pool-resource contracts](https://eel.is/c++draft/mem.res.pool) and
[Windows synchronous/asynchronous I/O](https://learn.microsoft.com/en-us/windows/win32/fileio/synchronous-and-asynchronous-i-o),
[CancelIoEx ownership rules](https://learn.microsoft.com/en-us/windows/win32/api/ioapiset/nf-ioapiset-cancelioex)
and [completion packet semantics](https://learn.microsoft.com/en-us/windows/win32/api/ioapiset/nf-ioapiset-getqueuedcompletionstatus).

See [library diagnostics and build policy](../../docs/diagnostics_policy.md) for optional destinations, `ATLAS_PROFILING=auto|on|off`, trace export and CPU/async timing semantics.
