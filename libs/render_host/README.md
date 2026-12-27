# Atlas render host

`atlas::render_host` provides composition-owned persistent render coordination.
The main thread owns window messages and admits increasing frame identities through
a bounded, nonblocking FIFO. The render thread constructs, calls, drains and
destroys the injected handler. The library creates no job pool and does not link
renderer, streaming, application or editor implementations.

Use `window::share_presentation()` for a synchronized native presentation endpoint.
Keep the native window alive and pumping until `try_stop_and_join(pump)` returns,
including failure paths. Bind `frame_channel<packet>` to an immutable CPU type
and use its `snapshot`, `handler`, `factory` and `loop` together. Optional content
is a `std::shared_ptr<const packet>` and must be safe to destroy on either thread.
Window-only consumers can continue using `render_loop` and `frame_handler`.

On the owning thread, `try_stop_and_join(pump)` returns a `loop_result`. The
first worker failure identifies the factory, render, drain or shutdown phase
and includes the frame ID for a failed render. Replace legacy `stop_and_join`
calls with this checked join. The factory and event pump must be `noexcept`.
A null factory result signals failed initialization. Handler operations return
`false` to reject a frame or report a failed drain or shutdown. For a graphics
object requiring application-side failure containment, pass `guarded_factory`
a synchronous guard that returns success only after its operation completes. `outcome()` reports `loop_errc::not_ready` until
cleanup is complete and returns the same terminal outcome on every later read.

An invalid configuration, failed slot allocation or failed thread creation
produces a finished loop whose outcome describes the startup error. Use
`try_admit` to distinguish saturation, invalid IDs, wrong-thread calls, startup
failure and closed admission. The `try_submit` shorthand accepts only a committed
snapshot. No rejected admission advances the ID or publishes a packet.

Rebuild handlers for the checked virtual hooks. After successful creation
the worker always runs `drain()`, then `shutdown()`, then the destructor, even
when a frame fails. Put GPU waits in `drain()`. Shutdown must tolerate a failed
wait. Keep resources protected by fences through native teardown. A completed
CPU frame records only a successful handler return. After join the queue is
empty and `accepted == completed + failed + discarded`.

See [renderer readiness](../../docs/render_host.md) for the complete
ownership, failure, backpressure and diagnostics contracts.
