# GPU resources and transfers

The renderer provides `resource_store`, a platform-neutral device-coordinator
API for buffers, typed 2D textures, shader-resource descriptors and
bounded uploads. Native implementation remains selected by
`ATLAS_TARGET_PLATFORM=windows` and `ATLAS_BUILD_WINDOWS_INTEGRATION`. There is no storage
access or widget dependency. Resources integrate with
[graphics pipelines and ordered passes](renderer_passes.md), including explicit
color/depth allocation roles and automatic fence tracking for draw/presentation use.

## Ownership and identities

Create a store from an existing `device`. It retains the device implementation,
inherits its diagnostics destinations and uses its retained CPU PMR resource for
fixed registry tables and transfer metadata. Multiple stores on one device share
the same queue/fence timeline and native GPU allocator; each has separate admission
limits, descriptor heap and handle provenance.

Buffer, texture and descriptor handles have distinct C++ types. Each contains a
store identity, slot and generation. They are process-local library identities,
not pointers, serialized asset IDs or IPC values. Foreign, stale, already released
and incorrectly typed identities fail before native mutation. `try_release` invalidates
immediately, while `try_collect` advances the slot generation only after safe reclamation.
Exhausted generation slots are never reused. A live descriptor retains its texture
slot/allocation even after the texture handle is released.

All GPU operations, queries and final destruction run on the creating device
coordinator. The store drains queued use before releasing its live/retired objects.
The device facade may be released earlier because the backend remains retained.
CPU workers must not call these operations or wait for GPU completion.

## GPU and CPU allocation

The pinned vcpkg graphics group includes MIT-licensed D3D12 Memory Allocator
3.2.0. It suballocates native default/upload/readback resources from GPU heaps.
This complements CPU mimalloc/PMR; it does not replace the CPU allocation policy.
Allocator-internal CPU bookkeeping and COM/driver allocations retain their vendor
allocation behavior. Owned fixed registry and transfer-vector storage uses PMR.

`max_allocation_bytes` charges the native aligned requirement queried before each
resource allocation, including retired resources. This is conservative admission
accounting, not a cap on whole heap reservations: D3D12MA can reserve larger blocks
and optimize individual placements. `reserved_heap_bytes` reports its device-wide
heap reservation separately. It excludes memory owned outside this allocator,
including swapchain buffers, and does not prove zero fragmentation.

Other limits bound resource slots, descriptor slots, in-flight command batches and
upload ring bytes, including native placement padding within each batch. Native
allocation failure returns a `resource_errc` without publishing a handle or
consuming the charged allocation budget.
No unbounded queue or silent eviction is used. Call `try_collect` at coordinator sync
points, then retry admission when appropriate.

## Upload and readiness

```cpp
atlas::renderer::resource_store resources{graphics};
if (!resources.initialization().has_value()) return 1;
const auto created = resources.try_create_texture({width, height});
if (!created.has_value()) return 1;
const auto texture = *created.value_if();
const auto view = resources.try_create_view(texture);
if (!view.has_value()) return 1;
const auto uploaded = resources.try_upload(texture, tight_rgba_bytes);
if (!uploaded.has_value()) return 1;

const auto ready = resources.try_ready(texture);
if (!ready.has_value()) return 1;
if (*ready.value_if()) {
    // Supply *view.value_if() to the draw packet.
}

// At a coordinator synchronization point, after the last draw.
if (!resources.try_wait(*uploaded.value_if()).has_value()) return 1;
if (!resources.try_release(*view.value_if()).has_value()) return 1;
if (!resources.try_release(texture).has_value()) return 1;
if (!resources.try_collect().has_value()) return 1;
```

New resources have no initialized contents. Uploads must cover the exact entire
buffer or tight mip chain. The texture format determines the byte width, and
sampled textures pack their levels in ascending order with no gaps. The upload
snapshots caller bytes into native
staging before returning. Source buffers may then be released; command allocators,
lists, staging and destination references remain pinned through the returned fence.
Texture rows use native copy footprints rather than assuming a tightly packed GPU
row pitch. Completed command objects are recycled only after their protecting fence.

`try_upload(span<const resource_upload>, stop_token)` snapshots a nonempty batch of at
most `max_resources` distinct buffer/texture targets, in caller order, into one
command list and one queue submission/fence. Individual overloads use the same path.
All handles, exact payload sizes and target roles are validated before native
admission; an invalid later entry cannot partially initialize an earlier target.
Duplicate destinations are rejected. The shared fence initializes and protects
every destination, including handles released immediately after submission.

```cpp
const std::array batch{
    atlas::renderer::resource_upload{vertices, vertex_bytes},
    atlas::renderer::resource_upload{texture, tight_rgba_bytes}};
const auto uploaded = resources.try_upload(batch, cancellation);
if (!uploaded.has_value()) return 1;
```

The first accepted upload lazily allocates one `max_staging_bytes` upload buffer.
Later uploads reuse free contiguous ranges; texture placements align to 512 bytes,
and native row/mip padding remains part of admission. The ring tries its current
tail, then wraps to zero. Fragmentation or an in-flight overlap rejects the whole
batch with `resource_errc::staging_budget`, even if disjoint free bytes would suffice. Transfer slot
exhaustion returns `resource_errc::capacity_exceeded`. Neither path waits or silently splits a batch.
`try_collect` releases protected ranges after their fences; the allocation stays owned
until store destruction. `staging_bytes` reports occupied ranges, including internal
padding, rather than retained ring capacity; `staging_allocations` and
`upload_submissions` expose cumulative allocation and accepted-batch counts.

Cancellation is checked before resolution, before staging allocation and immediately
before submission. A requested stop returns `resource_errc::cancelled` without publishing a
fence, changing resource states/readiness, advancing the ring cursor or retaining
an in-flight range. A late cancellation may leave the reusable ring allocation
created. After submission, releasing/cancelling a consumer retires its handles;
it cannot undo queued copies or recycle their staging before completion. Caller
payloads and request spans need only remain valid until the call returns.

`try_ready` tracks the latest full-upload fence, separately from the resource's last
GPU-use fence. Later draws/reads must not make initialized textures appear to be
loading again. A replacement upload creates a new readiness fence. `try_state` reports
scheduled state rather than execution completion. Explicit `try_transition` calls use
the same ordered queue and preserve initialized contents.

`completion_token` belongs to the device queue and differs from a CPU job handle.
Unknown future values and foreign-device tokens are rejected. `try_mark_used` extends
resource/descriptor retention through an already issued device submission; a view
also extends its texture's lifetime. Pass submission and transfers register actual GPU use internally.

`try_collect` never waits. `try_wait` is an explicit bounded coordinator operation and also
collects completed work. Diagnostic `try_readback` waits, returns exact buffer bytes or
tight RGBA rows, and restores the scheduled resource state; it is not a frame path.
Device-removal and live-device timeout behavior follow the
[renderer contract](renderer.md); no retry on a broken native context is promised.

## Jobs, diagnostics and content boundaries

Job workers prepare/decode/generate ready CPU data through the application's one
scheduler. The coordinator observes CPU completion and then submits the upload.
Resources, descriptors and fence bookkeeping are intentionally not dispatched as
tiny jobs. The renderer creates no pool. Optional [parallel recording](renderer_recording.md)
and [content orchestration](renderer_content.md) use separate consumer adapters. Consumers obtain source bytes from the streamer, never through renderer I/O.

A native memory-consumer integration test uses two attached, capture-free child
jobs to fill independently cache-line-aligned PMR rows, joins them before upload,
and verifies GPU readback. Its small payload proves ownership, scheduler reuse and
the CPU/GPU boundary; it is not a performance recommendation or threshold benchmark.

Injected diagnostics capture initialization, resource creation, uploads, transitions,
descriptor creation, reclamation, readback and explicit waits. Lifecycle logging
remains separate from per-frame work. Checked operations report failures to diagnostics.
`ATLAS_PROFILING=auto|on|off` follows the [shared policy](diagnostics_policy.md).
These are CPU wall intervals, not GPU timestamp measurements. Admission statistics
are observational counters rather than automatic application analytics.

## Validation

WARP tests use CPU-signaled GPU queue gates, not sleeps, to prove that in-flight
resources/staging/descriptors cannot be reused. Other cases cover exact buffer and
odd-width texture roundtrips, reuploads, transitions, stale/foreign identities,
descriptor parent retention, byte/slot exhaustion, owner-thread checks and readiness
independent of later GPU use. SDK-free validation covers descriptions and explicit
backend unavailability. Native SDK/vendor headers remain restricted to Windows paths.
