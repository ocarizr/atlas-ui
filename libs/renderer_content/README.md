# Atlas renderer content

`atlas::renderer_content` orchestrates streamer buffers, ready-job image/shader
preparation and coordinator-owned GPU content. It links renderer and streaming;
the renderer itself still has no storage, codec or job dependency.

`image_limits::try_validate` and `image_data::try_validate` return typed errors
for invalid limits, empty dimensions, budget overflow or a mismatched RGBA8
payload. The checks allocate nothing. `texture_upload::ready` releases decoded
pixels on successful fence collection. Cancellation can drop the CPU copy while
the resource store retains staging and native allocations through their fences.

Consume a request once with `get()` and inspect its result before accessing the
payload. An admission refusal is ready immediately. A worker receives
`wrong_thread` without consuming the request. Acquisition, codec and dispatch
causes remain separate. SDK-free builds return an empty native decoder and
`read_image` reports `unavailable` unless the caller injects a decoder.

`texture_upload::create` admits a complete texture and view or rolls back the
partial upload. `binding()`, `cancel()`, `pipeline_cache::get` and `clear()`
report renderer failures explicitly. Cache size is unavailable to a foreign
coordinator.

See [content integration](../../docs/renderer_content.md) for ownership,
cancellation, bounded image decoding, exact-key pipeline caching and application
usage. Windows uses WIC on memory buffers; SDK-free callers can inject a decoder.
