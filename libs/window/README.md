# Window

`atlas::window` owns an OS client area without exposing SDK types. Create, pump,
resize and destroy it on one thread. Titles are UTF-8; client dimensions are
physical pixels. Initial dimensions must be between 1 and 16384. Message snapshots
report minimized/closed state and DPI relative to 96 DPI.

Check `window_options::validate().ok()` for title and size constraints before
creation. After construction check `window::valid()`. `error()` preserves the
creation outcome with a portable `window_errc` and optional numeric native code.
Invalid windows hold no live native handle and can be destroyed safely.
Native creation checks UTF-8, acquires an input identity and releases the handle
if initial sizing fails. Allocation of shared ownership metadata remains subject
to the process-wide exhaustion policy.

Rebuild C++ consumers against the matching headers and library. The window and
snapshot layouts changed. Check the returned `window_error` with `.ok()` after
`resize`, `request_close`, `cancel_close` and `wait_for_events`. Invalid or
foreign-thread operations leave native state and input untouched. Rejected
`state()` and `poll_events()` reads return a closed snapshot with a non-success
`error`. This distinguishes rejection from an ordinary close request.

`poll_events()` dispatches pending messages. `wait_for_events()` provides a bounded
coordinator wait when minimized or occluded. `request_close()` hides the window
and marks it closed; it does not invalidate a handle retained by a presentation
surface. Closing one client does not post a process-wide quit message.

`cancel_close()` clears the close request, restores the initial visibility,
and publishes the open state to presentation leases. An authoring application
can call it on the owner thread when a final save or checkpoint fails.

`take_input()` returns `result<input::event_batch, window_error>` and drains
up to 256 normalized primary-pointer/basic key packets after
polling. Signed coordinates are physical client pixels. Overflow publishes an
explicit source reset instead of silently dropping a release. Native dispatch
allocates no event storage and invokes no UI callbacks. See
[UI input transport](../../docs/ui_input.md#native-transport) for keys and limitations.

The application declares DPI awareness (game/editor use PerMonitorV2). The library
does not silently change process-global DPI policy. Native code is selected through
`ATLAS_TARGET_PLATFORM=windows` and `ATLAS_BUILD_WINDOWS_INTEGRATION=ON`. With SDK
integration disabled, configuration checks still run and valid creation requests
report `window_errc::backend_unavailable`. Only Windows has a native adapter.

For a dedicated render coordinator, obtain `presentation_target` with
`share_presentation()` on the window owner. Check the lease with `valid()`.
Rejected leases preserve the acquisition error, and a moved-from lease reports
`window_errc::empty_target`. The endpoint publishes synchronized snapshots
and retains an immutable native handle without exposing SDK types. The private
presentation interface exposes only state and handle reads. Input draining,
message dispatch, resize, closing and cancellation stay on the native owner.
Keep the native window alive and pumping until all leased surfaces and endpoint copies are released;
destroying a window with active leases is a contract violation and terminates.
See [renderer readiness](../../docs/render_host.md).

Device normalization and the bounded queue belong to [input](../input/README.md).
Window forwards private native messages; semantic actions/context policy remain
in the application-owned input system.
