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
Domains provide `try_create`, `try_reload`, `try_call` and `try_deliver_messages`.
Each returns a `script_result<T>` with an owned success payload or a small
`script_failure`. Inspect `code` for `host` (including stale handles, invalid
protocols and admission failures), `lua`, `memory` (Lua allocation failure),
`instruction_limit` or `service`. Only the last case carries a meaningful
`service` code. No diagnostic strings or interpreter references are borrowed.

Implement `synchronous_service::invoke` with `service_result::success()` for
zero results, `service_result::success(std::move(values))` for owned scalars
or `service_result::failure(service_error::rejected)` for rejection. Additional
causes are `unavailable`, `capacity` and `failed`. The host converts unexpected
implementation exceptions to `failed` before returning to Lua. Legacy throwing
callers receive a runtime error on a service failure and no longer receive
project-defined exception types. Rebuild consumers when adopting this interface.

A failed invocation discards its staged commands, requests and listener edits,
cancels outstanding work and requires reload. Earlier accepted calls remain
committed. Services must stage their own external side effects until their owner
accepts the phase. Failed candidate loads preserve the prior generation. The
message cursor consumes a failed attempt once and revalidates the remaining
destinations on the next delivery.

## Lua linkage and migration limits

The protected entry restores the stack, hook, root environment and borrowed
execution context on exit. A callback failure stays latched even if a development
agent catches the Lua error. The pinned C++ Lua library still unwinds through
the private VM callback frames to `lua_pcall`. These frames require C++ exception
support. Legacy validation and throwing APIs also remain. Checked owner APIs and
the application service adapter contain failures at their boundaries.

The development debugger, LuaUnit runner and distributed library use the same
Lua C++ linkage. Switching to Lua C would require a separate C-only bridge that
keeps every long jump away from live C++ objects. A separate vendor adapter
would need to contain callbacks, hooks, loading and cleanup on its own side
of the ABI. Neither change is part of this migration.
