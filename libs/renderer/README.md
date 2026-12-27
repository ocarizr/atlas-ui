# Renderer

`atlas::renderer` provides a platform-neutral C++20 device and presentation API.
The current backend is Windows Direct3D 12. It depends on `atlas::window` and `atlas::diagnostics`, with
private native dependencies on D3D12, DXGI, pinned DXC and D3D12 Memory Allocator. It has no UI, jobs,
streamer, editor or gameplay dependency.

Installed consumers must load the `atlas_diagnostics` and `atlas::result` dependencies before importing the
window/renderer target exports, and load native DXC/D3D12MemoryAllocator packages for Windows builds; build-tree consumers receive these prerequisites
through their declared CMake component dependencies.

```cpp
atlas::window::window target{{"Example", 960, 540, true}};
if (!target.valid()) return 1;
auto graphics = atlas::renderer::device::try_create();
if (!graphics.has_value()) return 1;
auto presentation = atlas::renderer::presentation_surface::try_create(
    **graphics.value_if(), target.share_presentation());
if (!presentation.has_value()) return 1;
auto& surface = **presentation.value_if();
while (true) {
    const auto state = target.poll_events();
    if (!state.error.ok()) return 1;
    if (state.close_requested) break;
    if (!surface.try_resize({state.width, state.height}).has_value()) return 1;
    const auto frame = surface.try_render_frame();
    if (!frame.has_value()) return 1;
    const auto result = *frame.value_if();
    if (result == atlas::renderer::frame_result::surface_closed) break;
    if (result == atlas::renderer::frame_result::suspended ||
        result == atlas::renderer::frame_result::occluded) {
        if (!target.wait_for_events().ok()) return 1;
    }
}
```

Use the creating thread for all calls and destruction. Surfaces retain native
device/window lifetimes and drain GPU work before release. The caller supplies
current physical dimensions; zero-size surfaces suspend submission. Device
removal is terminal; destroy/recreate services rather than
continuing to render after native errors. A live-device drain timeout terminates
teardown to prevent release of resources still in use by the GPU.

Optionally pass a shared `std::pmr::memory_resource` as the second device argument;
the application selects and owns allocator policy. Frame bookkeeping retains it.
CPU PMR is separate from GPU allocation and does not override third-party heaps.

For native pixel tests select `adapter_preference::software` and call
`try_readback_last_frame()` after a submitted frame. This synchronizes GPU work and
returns tightly packed RGBA8 bytes; it is a diagnostic path. `device::try_info()`
reports adapter identity and actual debug-layer availability. Tests can request
`debug_validation::required` when the host has Graphics Tools installed.

The original startup triangle remains a diagnostic probe. The generic draw API
uses immutable passes; no resource loading is performed here. See the
[renderer contracts](../../docs/renderer.md) for resources,
passes, job recording, content orchestration and production-readiness gates.

After building, run `atlas_game` or `atlas_editor` for clipped panels and streamed textured rows, `--warp`
for software presentation, `--graphics-smoke-test` for three hidden WARP frames,
or `--smoke-test` for the existing headless bootstrap. Graphics smoke checks require
a textured UI frame to reach presentation. The shared UI demonstration draws
clipped panels and textured rows through [the UI adapter](../ui_renderer/README.md).

See [library diagnostics and build policy](../../docs/diagnostics_policy.md) for optional destinations, `ATLAS_PROFILING=auto|on|off`, trace export and CPU/async timing semantics.

The resource API provides `resource_store` in `<atlas/renderer/resources.hpp>`. See [GPU resources and transfers](../../docs/renderer_resources.md) for typed handles, byte/slot quotas, descriptor retention, upload readiness and destruction fences.

The pass API provides `pass_renderer` and `frame_plan` in
`<atlas/renderer/passes.hpp>`. See [pipelines and ordered passes](../../docs/renderer_passes.md)
for builtins/custom in-memory shaders, fixed vertex ABI, color/depth targets,
blending, viewport/scissor, transactional validation and presentation. Editor and
game render shared UI packets through this path and the separate UI adapter.

The checked path starts with `device::try_create` and `resource_store::try_create`.
Use `try_info` and `try_debug_error_count` on the coordinator to distinguish a
failed query from an empty validation queue. Resource creation, full-payload
uploads, waits, readback and retirement expose `resource_result<T>`. Check each
result before consuming a handle or fence. Batch admission validates all targets
before the queue receives work. Rejected batches leave initialization unchanged.

Call `frame_plan::try_create` to isolate mutable descriptions once, then reuse it for
unchanged content or copy its shared immutable owner without allocation.
Snapshots retain parameter storage and handle identities. The caller owns
the corresponding GPU resources. Both `try_submit` overloads revalidate current
bindings and borrow snapshot parameters through joined recording. See the
[allocation profiles](../../docs/renderer_frame_allocations.md).

`validate_frame` returns the first `frame_errc` using the same simulation as
submission. It allocates scratch storage on the coordinator and leaves GPU work
and registry state unchanged. The checked submission result contains either a
completion token or a `recording_errc`. Each `recording_task::try_run()` publishes
one terminal CPU outcome. Repeated claims leave it intact. The coordinator
checks every `outcome()` before submitting commands. Checked render callbacks report
failure directly to the render host so cleanup still runs on the coordinator.

`resource_store::try_collect(token)` checks device provenance and issued values
before observing the fence. Invalid and pending points reclaim nothing. A
completed point permits collection up to the observed GPU watermark, with
descriptor references released before their parent allocations. Device loss
and coordinator misuse still use the native and ownership error paths.

The recording API provides a joined `recording_executor` interface and bounded contiguous
command batches. The optional `atlas::renderer_jobs` adapter reuses an injected
application dispatcher; core rendering remains independent of jobs. See
[parallel recording](../../docs/renderer_recording.md) for ownership, failure
atomicity, cancellation, profiling, benchmarking and application
main/render-thread ownership.

The Windows backend caches graphics bindings per command list, resets the cache
with that list and invalidates root arguments when the root signature object changes.
See [state binding measurements](../../docs/renderer_state_bindings.md) for setter counts,
CPU submission timings and their validation limits.

The separate [renderer content consumer](../renderer_content/README.md) provides
streamer-fed image/HLSL preparation, native buffer decoding, fenced texture ownership
and device-local pipeline caching. Core rendering still performs no file access.

The device API provides `device::try_status()` and typed fail-stop device-loss reporting,
fence-completed GPU duration counters, visibility probes and cross-thread native
presentation through a synchronized window lease. Application-owned
`atlas::render_host` coordinates the persistent render thread; renderer still owns
no thread or pool. See [readiness](../../docs/render_host.md) and the
[remaining renderer/streaming gaps](https://github.com/ocarizr/atlas-ui/issues/26).
