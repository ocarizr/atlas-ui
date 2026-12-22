# Atlas render host

`atlas::render_host` provides composition-owned persistent render coordination.
The main thread owns window messages and admits increasing frame identities through
a bounded, nonblocking FIFO. The render thread constructs, calls, drains and
destroys the injected handler. The library creates no job pool and does not link
renderer, streaming, application or editor implementations.

Use `window::share_presentation()` for a synchronized native presentation endpoint.
Keep the native window alive and pumping until `try_stop_and_join(pump)` returns,
including exception paths. Bind `frame_channel<packet>` to an immutable CPU type
and use its `snapshot`, `handler`, `factory` and `loop` together. Optional content
is a `std::shared_ptr<const packet>` and must be safe to destroy on either thread.
Window-only consumers can continue using `render_loop` and `frame_handler`.

On the owning thread, `try_stop_and_join(pump)` returns a `loop_result`. The
first worker failure identifies the factory, render, drain or shutdown phase
and includes the frame ID for a failed render. The legacy `stop_and_join(pump)`
rethrows that same cause. Both joins require a valid event pump and propagate
its exceptions to the caller. `outcome()` reports `loop_errc::not_ready` until
cleanup is complete and returns the same terminal outcome on every later read.

Rebuild handlers for the new virtual `drain()` hook. After successful creation
the worker always runs `drain()`, then `shutdown()`, then the destructor, even
when a frame fails. Put GPU waits in `drain()`. Shutdown must tolerate a failed
wait. Keep resources protected by fences through native teardown. A completed
CPU frame records only a successful handler return. After join the queue is
empty and `accepted == completed + failed + discarded`.

See [renderer readiness](../../docs/render_host.md) for the complete
ownership, failure, backpressure and diagnostics contracts.
