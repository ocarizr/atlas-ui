# Streaming

## Storage boundary and priority

Streaming infrastructure is the sole application-managed filesystem boundary: content, configuration, catalogs, codecs and rendering/audio consumers do not independently open files. Composition roots register sources and asset IDs. Build tools and isolated test-fixture setup are outside this running-application contract. The API exposes reads only; no storage write adapter is implemented.

Consumers receive owned immutable bytes or an error. Typed mounts support
metadata lookup, exact ranges and bounded full-asset reads by stable asset ID
across memory, loose files and plain asset bundles.

## Read contract

`atlas::streaming` provides `asset_streamer`, an immutable `asset_catalog` and configurable `streamer_limits`:

- `memory_asset` pins shared immutable bytes; callers must not mutate them through another alias. `loose_file_asset` registers an authorized local path that media consumers never receive.
- `read(request, completion)` is thread-safe. The returned future observes callback completion/errors; only coordinators may wait. Worker consumers chain ready continuations.
- Memory copies and accepted read completions use the current direct job API with explicit payload ownership. Small/single-worker/busy-pool copies use one root; substantial memory copies may use disjoint attached children with a bounded grain policy. One persistent dedicated I/O thread acquires file bytes before dispatching ready CPU work. No thread is created per request and CPU workers never wait on disk.
- Default limits are 4 MiB per read, 32 pending operations and 64 MiB of requested output bytes, including retained consumer results. Oversized requests and exhausted admission budgets fail before callback/I/O dispatch. Split larger assets into ranges.
- Exact ranges must fit the source; empty reads at EOF are valid. Unknown IDs, null memory backing, missing files and invalid ranges return an exception through `read_result`. Partial bytes are never published.
- Callback exceptions reach the future. If the scheduler has stopped, the future reports dispatch failure and no callback runs on the wrong thread.
- Creating-coordinator `shutdown()` rejects new requests, drains accepted reads/callbacks, joins I/O and is idempotent. Destroy on that same coordinator and keep the Job System alive until draining finishes. Completion jobs must not shut down their streamer or wait for another read.

Retained output buffers belong to consumers and remain charged until their final owner releases them. A shared PMR resource can replace default payload allocation without changing storage logic; outputs retain allocator ownership beyond streamer destruction. The quota excludes metadata, source bytes, alignment overhead, allocator cache retention and OS caches. It is not a process-wide memory bound or a guarantee against fragmentation. Shutdown does not aggregate callback exceptions: observe futures or explicitly route errors through consumer diagnostics.

CMake selects one platform implementation behind a fixed private file interface.
`ATLAS_TARGET_PLATFORM=windows` is supported; other enumerated targets are reserved
and rejected until implemented. Native Windows file reads live under the Windows
boundary; the SDK-free validation profile selects a standard-library reference
backend. Windows uses bounded overlapped reads through IOCP: four concurrent
file slots by default, configurable with `max_io_requests`. Queued cancellation
avoids file admission; active cancellation requests `CancelIoEx` and retains the
buffer/OVERLAPPED until OS acknowledgment, including completion races. Shutdown
drains; callers request stop explicitly when aborting. The reference backend remains
serial and cannot interrupt a blocked read. Native open/metadata/allocation still
run on the I/O owner, not CPU workers. Per-read CPU priority applies to ready work.

## Backend and lifetime

Windows native builds select an IOCP storage adapter with bounded concurrent
operations and specific-operation `CancelIoEx`. A persistent I/O owner processes
completion; buffers and handles remain alive until native acknowledgment. Queued
cancellation does not require a native slot. CPU workers remain available while
storage waits. SDK-free validation uses a serial reference file backend.

Request, active-operation and retained-output quotas have separate meanings.
Retained payload bytes stay charged until their final owner releases them. PMR
selection does not guarantee zero fragmentation or bound metadata, third-party
heaps, allocator retention or OS caches. Raw read futures remain ordinary future
objects; coordinators must avoid consuming them twice.

## Source generations

A typed asset keeps its persistent ID across moves. Its catalog revision advances
when its bytes or importer settings change. Every mount also has a distinct
process-local generation. A publication owner checks the completion stamp against
its **current** mount immediately before installing the result, on the same owner
that replaces mounts. A completed buffer and its original catalog stay valid for
existing owners after replacement.

Loose mount preparation captures a file version and its extent together. On
Windows, each read checks the volume, file ID, creation time, last write time,
change time and size on the overlapped handle that will serve the request. A
writer can replace or truncate the source between reads. During a versioned
read, the handle excludes concurrent writers until native completion. A changed
version delivers `source_changed` through the callback, even for a range that
still fits. Filesystems must support querying the native file ID and change
metadata for versioned registrations. An unavailable file delivers its
acquisition error. Remount after refreshing the catalog to read the new generation.

The SDK-free reference scans the full file at registration and during a
versioned read, checking length, modification time and a 64-bit FNV-1a content
fingerprint. It copies the requested range from that same scan. Both backends
use bounded temporary memory. These runtime checks detect changes relative to
registration. The editor's persisted SHA-256 identifies authored content across
imports. Legacy string-keyed `loose_file_asset` registrations continue to
resolve the path on each read. A composition root can register a `file_snapshot`
when it needs version checks on a string-keyed read.

The [bundle backend](asset_bundles.md#mount-and-read-transactions) applies these
generation checks to a single manifest and its member files. Logical requests
can span encoded chunks in different files without exposing paths to consumers.
The mount validates metadata through streaming before accepting requests.
`catalog_streamer::metadata` returns the typed reference, logical byte length,
revision and mount generation from the mounted catalog without opening storage
or consuming read capacity. `catalog_streamer::read_full` resolves the extent
internally using a caller-supplied byte ceiling and the usual streamer quotas.
See the [streaming API](../libs/streaming/README.md) for quotas, cancellation,
diagnostics and grain selection. Unresolved work is tracked in
[Streaming](https://github.com/ocarizr/atlas-ui/issues/25).

The [Windows file read study](streaming_file_read_study.md) measures per-read
acquisition and the effect of grouping ranges on native call counts and bytes.
