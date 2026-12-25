# Lua behavior

`atlas::scripting` provides restricted Lua 5.5.1 C++ execution. Standalone sessions
own an interpreter. Domain instances share one interpreter per domain. Public
dependencies are MVVM and the C++20 result contract. Public headers expose only
portable C++ types.

See [behavior contracts and examples](../../docs/scripting.md). Source bytes come
from the caller/streamer. Workers receive owned requests and weak completion
transport; they never enter the session's Lua state.

See [Lua development](../../docs/lua_development.md) for pinned authoring tools,
source identities and optional owner-thread LuaPanda attachment. The native
developer host and its loopback adapter are separate from the portable library.

The [shared-domain API](../../docs/scripting_domains.md) composes multiple isolated
behaviors in one physical interpreter, with catalog-only modules, scoped model
listeners, typed project services and value-only domain messages.

## Checked execution

Use `session::try_load` and `session::try_call` for standalone execution.
Domains provide `try_register_source`, `try_create`, `try_reload`, `try_begin_frame`,
`try_call`, `try_dispatch`, `try_synchronize`, `try_take_requests`,
`try_deliver_results` and `try_deliver_messages`. Session and domain debugger
attachment and detachment also return a checked outcome.
Each returns a `script_result<T>` with an owned success payload or a small
`script_failure`. Inspect `code` for `host` (including stale handles, invalid
protocols and admission failures), `lua`, `memory` (Lua allocation failure),
`instruction_limit` or `service`. Only the last case carries a meaningful
`service` code. The failure owns up to 192 diagnostic bytes, available from
`message()` while that failure lives, even after a failed reload discards its VM.
Never use message text for control flow.

`domain::enqueue` returns a `message_result`. A rejected destination, frame,
sequence, payload or capacity check leaves the accepted sequence and byte budget
unchanged. Checked broadcasts stop at the first rejected callback and keep
the successful prefix. Before transferring any unissued request,
`try_take_requests` checks all enabled instances for availability.

Implement `synchronous_service::invoke` with `service_result::success()` for
zero results, `service_result::success(std::move(values))` for owned scalars
or `service_result::failure(service_error::rejected)` for rejection. Additional
causes are `unavailable`, `capacity` and `failed`. Implementations report
their own failures through this result. The adapter checks the response
against the declared schema before returning to Lua.

Native callable contexts expose `fail(reason)` to reject an invocation. A
missing `get` value or a refused producer command also marks that invocation
failed. Use `try_evaluate_condition` to distinguish a blocked condition from
an execution error. Use `valid()` for session and domain configuration checks.

A failed invocation discards its staged commands, requests and listener edits,
cancels outstanding work and requires reload. Earlier accepted calls remain
committed. Services must stage their own external side effects until their owner
accepts the phase. Failed candidate loads preserve the prior generation. The
message cursor consumes a failed attempt once and revalidates the remaining
destinations on the next delivery.

## Lua linkage and failure handling

The protected entry restores the stack, hook, root environment and borrowed
execution context on exit. A callback failure stays latched even if a development
agent catches the Lua error. Atlas callbacks return to their trampoline before
raising a Lua binding failure. Nested module execution and diagnostic regions
also use protected calls. The pinned vendor library implements Lua error
handling internally. Atlas sources compile with C++ exceptions disabled.

The Lua allocator checks the configured byte limit and optional
`session_limits::admit_storage` before requesting storage from the retained
memory resource. Rejection returns an allocation failure to Lua and leaves
the old block intact. The resource must satisfy admitted allocations.

The development debugger, LuaUnit runner and distributed library use the same
Lua C++ linkage. The runner keeps response payloads in the fixture that owns
the protected call. The loopback debugger reports failed sends and receive
limits explicitly, and a refused attachment restores normal execution.
