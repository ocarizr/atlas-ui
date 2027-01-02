# Architecture

## Libraries and composition roots

Atlas uses explicit ownership and small CMake libraries. Applications select
services and own their lifetimes. Domain logic stays independent of native SDKs
and application implementations. DDD defines vocabulary and invariants; ECS and
data-oriented storage do not require an object-heavy domain model.

Product delivery targets viewport UI, its self-authored editor and standalone UI
applications. Shared services remain reusable within that boundary. See the
[product scope](scope.md); world/scene rendering and authoring are not delivery
requirements.

| Library | Current responsibility |
| --- | --- |
| `scripting` | Owner-thread Lua behavior, protected model demands and value-only native work transport |
| `ui_scripting` | UI lifecycle/input event adapters and validated response flags |
| `mvvm` | Independent typed ViewModel schemas/state and bounded observable actions/events |
| `mvvm_content` | Memory-only XML authoring and equivalent native factory generation |
| `ui_mvvm` | Compiled property/event bindings between UI and independent models |
| `jobs` | Persistent workers, dispatch/dependencies, joins, ranges, cancellation and callbacks |
| `memory` | Checked allocation, capacity reservations and runtime PMR accounting |
| `result` | Typed values and errors at fallible C++ boundaries |
| `input` | Device state, frame snapshots, action maps and bindings |
| `localization` | Language contexts, string tables, plurals and direction |
| `accessibility` | Independent semantic snapshots and bounded asynchronous assistive requests |
| `accessibility_host` | Platform-selected native accessibility window endpoint |
| `diagnostics` | Logging, metric snapshots and bounded trace collection/export |
| `jobs_diagnostics` | Optional scheduler observer forwarding logs and profiling |
| `asset_catalog` | Typed asset identities and validated catalog snapshots |
| `asset_bundles` / `asset_crypto` | Offline bundle planning, storage transforms and checked cipher operations |
| `streaming` | Loose and bundle mounts, exact-range reads, retained-byte/request budgets and storage adapters |
| `window` | Native window lifecycle, messages and synchronized presentation leases |
| `renderer` | Platform-neutral device, resources, passes, fences and presentation |
| `renderer_jobs` | Joined recording through an injected dispatcher |
| `renderer_content` | Streamer-fed image/HLSL preparation and fenced GPU ownership |
| `render_host` | Bounded immutable main/render frame handoff and lifecycle coordination |
| `ui_images` | Nonblocking image acquisition, immutable decoded leases and bounded GPU residency |
| `ui_renderer` | Ordered paint packets, clipping and adjacent graphics batching |
| `ui_text` | Text measurement, shaping and glyph atlases |
| `ui` | Element state/snapshots, immutable commands, joined phases and constrained measure/arrange |
| `ui_content` | XML documents, prepared views, instance construction and screen transitions |
| `editor_flow` | Flow graph authoring, validation, persistence and preview |
| `ipc` / `protocol`, `preview_session` | Generated gRPC/Protobuf contracts and isolated preview admission |
| `application` | Common executable bootstrap and service composition |

## Authoring, preview and playback

The [editor](editor.md) owns the document being edited, selection, undo history
and recovery files. It can open individual XML documents or an
[external project](projects.md). Workspace panels use the shared UI libraries.
Installed and project Lua tools request editor commands through the host.

Preview runs **in the editor process**. Applying a snapshot builds a candidate
runtime instance. Failed replacement leaves the previous preview usable.
The [Flow workspace](editor_flow.md) applies the same separation between graph
edits and live navigation. A retired screen cannot direct its successor.
The optional [preview protocol](../protocols/session.proto) keeps the v1
`PreviewControl.Handshake` and its original field numbers. Local authoring
and preview APIs run without a channel. The v2 `PreviewSession` service uses
the following rules implemented by [preview_session](../libs/ipc/include/atlas/ipc/preview_session.hpp).

- One owner serializes calls and dispatch for an endpoint. `Open` requires
  version 2 and a nonempty editor session ID. It echoes recognized capabilities
  once, ignores unknown offers and refuses to evict an active connection.
- Each successful open assigns a new generation and starts at revision zero.
  Use a fresh session ID after restarting the endpoint. Submit the exact
  acknowledged ID, generation and revision with each operation. Clients
  should wait for acknowledgement before sending dependent operations.
- An accepted XML replacement advances the revision even if the host later
  reports validation errors. The revision identifies the submitted document.
  Commands, logical input and selection leave it unchanged. Selection uses
  document IDs and an empty ID clears it. Negotiated diagnostics attach only
  to an accepted reply for the current document. No ECS handles cross the wire.
- Set a finite deadline on each RPC. The adapter must translate the remaining
  budget into a steady-clock deadline and signal the stop token on cancellation.
  Admission checks both before changing state. Cancellation after admission
  cannot undo dispatch. If the outcome is unknown, reconnect and resubmit
  the document before continuing. Avoid replaying commands automatically.
- Explicit disconnect requires the current base. On transport loss the owner
  retires the affected generation with `transport_lost`. Late notifications
  cannot close a replacement connection. Reopen and negotiate again.

The generated service and admission library leave RPC hosting, transport
notifications, XML validation and operation execution to the composition root.
Launching a separate preview process, transporting frames and recovering that
process remain future work.

`atlas_game` can resolve a project or a packaged startup document. Its built-in
demo remains available without an authored startup asset. The player owns its
own runtime state and uses the same layout, paint and rendering libraries.

## Native boundary

Public headers expose neither Windows SDK types nor COM/D3D12 objects. Native
sources and vendor integration live under `libs/platform/windows/`; native tests
live under `tests/platform/windows/`. `ATLAS_TARGET_PLATFORM` selects the target,
and CMake selects only the implemented native sources. An SDK-free unavailable
backend validates portable contracts on Windows; it is not another supported OS.
See [portability and naming](portability_and_naming.md).

## Concurrency and ownership

Main owns window messages. An application-owned render coordinator owns device,
resources and submission. Workers execute ready CPU work; they do not wait on disk,
GPU fences or presentation. One injected pool serves all consumers. Immutable
snapshots cross thread boundaries through explicit synchronization and bounded
handoff. Graphics completion uses GPU fences, distinct from CPU job completion.

The live UI tree and its single bound command producer are owner-affine. EnTT stores
private node components; immutable batches carry session identities across publication
boundaries. The [layout engine](ui_layout.md) publishes immutable geometry after joined
measure/arrange work. [Input routing](ui_input.md) uses that geometry for hit
testing, focus and capture. Widget handlers record commands for the owner
to apply. Ordered paint and streamed images reach the renderer as immutable
values with explicit lifetimes.

## Data and allocation

XML is the serialized-content policy, YAML is configuration, and Protobuf is IPC.
Tool-owned JSON/YAML formats follow their tools. `ui_content` reads widget
documents and `mvvm_content` reads model definitions or generates factories.
The [offline content tools](assets.md#packaging-boundary) prepare assets,
reuse eligible products during incremental cooking and write a relocatable
manifest and its members. The streamer resolves typed IDs and byte ranges
against the selected mount before consumers see the payload.

Composition roots inject a retained PMR resource into allocating consumers.
CPU PMR, GPU D3D12MA allocation and third-party/driver heaps are separate domains.
See [memory](../libs/memory/README.md) and [assets](assets.md).

See [ViewModel contracts](mvvm.md) for data-authored fields, observable state,
independent native factories and explicit UI adapter boundaries.
