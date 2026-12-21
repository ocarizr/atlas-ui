# Atlas render host

`atlas::render_host` provides composition-owned persistent render coordination.
The main thread owns window messages and admits increasing frame identities through
a bounded, nonblocking FIFO. The render thread constructs, calls, drains and
destroys the injected handler. The library creates no job pool and does not link
renderer, streaming, application or editor implementations.

Use `window::share_presentation()` for a synchronized native presentation endpoint.
Keep the native window alive and pumping until `stop_and_join(pump)` returns,
including exception paths. Bind `frame_channel<packet>` to an immutable CPU type
and use its `snapshot`, `handler`, `factory` and `loop` together. Optional content
is a `std::shared_ptr<const packet>` and must be safe to destroy on either thread.
Window-only consumers can continue using `render_loop` and `frame_handler`.
See [renderer readiness](../../docs/render_host.md) for the complete
ownership, failure, backpressure and diagnostics contracts.
