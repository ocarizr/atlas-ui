# Atlas UI

Reusable C++20 foundations for viewport UI runtime and authoring tools. The architecture
separates portable contracts from native adapters; Windows Desktop x64 with
Direct3D 12 is the only supported and validated platform.

The product scope is a self-authored UI editor and a toolchain for standalone
viewport UI applications. World-space UI, scenes and 3D presentation are outside
the committed scope. See [scope](docs/scope.md) and [asset management](docs/assets.md).

## Current capabilities

Atlas includes a persistent job system, bounded asynchronous memory/loose-asset
streaming, explicit shared PMR allocation, injected logging/metrics/profiling,
native windows and generic graphics resources/passes. Optional worker recording
uses the application's existing pool. A bounded render host separates window
messages from graphics coordination.

The game host loads [projects](docs/projects.md) and packaged UI, with a
built-in rendering demo when no startup asset is selected. The
[Atlas Editor](docs/editor.md) provides hierarchy selection, an inspector,
undo/redo, XML persistence and an isolated in-process preview. The independent
UI library owns an EnTT-backed element tree with transactional requested properties,
selective invalidation and immutable command batches with conflict diagnostics.
Named serial/work phases reuse the shared job pool, with bounded ranges and sequential fallback.
Layout measures and arranges constrained boxes, overlays and stacks with immutable
geometry, revision-checked publication and independent-root reuse.
Bounded intra-root panel measurement is available as an opt-in execution policy.
Typed canvas slots support normalized anchors, offsets and placement pivots;
general visual origins remain separate from layout geometry.
Stacks support remaining-space distribution, opt-in weighted sizing and stable
child order without mutating the live hierarchy.
Directional sibling boundaries provide acyclic placement and remaining-space sizing
within intrinsic canvas domains.
Ordered rectangle painting supports clipping, adjacent batching and streamed images.
Owner-thread input adds clip-aware hit testing, capture/bubble routing, primary-pointer
capture, focus and ordered lifecycle events. Scoped spatial/explicit navigation supports
portable keyboard and semantic actions with optional wrapping. Independent input actions provide
priority contexts, bindings, modifiers and hold/tap triggers. Native device packets
and semantic actions feed owner-thread interaction; expensive work remains in joined job phases.
Independent data-defined ViewModels provide observable typed slots, actions/events, XML authoring
and compiled factory generation. UI adapters publish property bindings and route events into
model actions at explicit sync points.
[Accessibility](docs/accessibility.md) provides independent semantic snapshots, owner-thread action
requests and a platform-selected Windows UI Automation adapter.
[Localization](docs/localization.md) adds independent language contexts, XML string tables,
cardinal plurals and direction-aware text refresh.
Owner-thread Lua behavior adds protected typed model commands, lifecycle/input adapters
and bounded native job/result mailboxes. Scripts and workers share values without sharing a VM.
The [content tools](docs/assets.md#packaging-boundary) support full and incremental
cooking and relocatable bundles. Media playback and out-of-process preview
remain future work. Gameplay belongs outside this reusable-technology repository.

| Area | Integration |
| --- | --- |
| Build | C++20/CMake, MSVC 2022 or clang-cl, Ninja |
| Graphics | Direct3D 12, DXC, D3D12 Memory Allocator |
| CPU allocation | Application-selected shared PMR, mimalloc or system backend |
| Data policy | XML content, YAML configuration, Protobuf/gRPC IPC |
| Dependencies | Pinned vcpkg baseline; EnTT, pugixml, libyaml, yaml-cpp |
| Media dependencies | AV1/dav1d, Opus/libopus, WebM/libwebm; Windows XAudio2 2.9 |
| Tests | GoogleTest/CTest and pytest |

## Development

```powershell
. ./scripts/initialize_toolchain.ps1
./scripts/bootstrap_dependencies.ps1
cmake --preset windows-msvc
cmake --build --preset windows-debug
ctest --preset windows-debug
```

See [Windows development](docs/windows_development.md) and
[Contributing](CONTRIBUTING.md). Runtime contracts and supported limitations are
documented in this repository. Delivery planning, acceptance criteria and
dependencies live in [Issues](https://github.com/ocarizr/atlas-ui/issues) grouped by
[Milestones](https://github.com/ocarizr/atlas-ui/milestones); no GitHub Project is required.

## Component validation

Each row has independently named CI checks and uses compiled prerequisite artifacts.
The marks below describe configured checks, not live results; actual outcomes appear
on each PR/main workflow run. Formatting and asset validation run globally.

| Component | Debug/tests | Release/tests | ASan | MSVC analysis | clang-tidy | Coverage | SDK-free |
| --- | --- | --- | --- | --- | --- | --- | --- |
| [Accessibility](libs/accessibility/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Semantic contracts |
| [Accessibility host](libs/accessibility_host/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Unavailable backend |
| [UI](libs/ui/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Tree/frame contracts |
| [UI images](libs/ui_images/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Injected decode contracts |
| [Result](libs/result/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | C++20 header |
| [Localization](libs/localization/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Tables and injected rules |
| [UI text](libs/ui_text/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Atlas and paint contracts |
| [UI renderer](libs/ui_renderer/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Packet contracts |
| [MVVM](libs/mvvm/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Scripting](libs/scripting/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [UI scripting](libs/ui_scripting/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Flow authoring](libs/editor_flow/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [UI authoring](libs/ui_content/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [MVVM content](libs/mvvm_content/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [UI MVVM](libs/ui_mvvm/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Input](libs/input/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Window](libs/window/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Contracts only |
| [Renderer](libs/renderer/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Contracts only |
| [Render host](libs/render_host/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Handoff contracts |
| [Renderer readiness](tests/renderer_readiness/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Explicit unavailability |
| [Renderer jobs](libs/renderer_jobs/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Executor contracts |
| [Renderer content](libs/renderer_content/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Injected decode contracts |
| [Jobs](libs/jobs/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Memory](libs/memory/CMakeLists.txt) | Yes | Yes | System backend | Yes | Yes | Yes | Yes |
| [Memory consumers](tests/memory_integration/CMakeLists.txt) | Yes | Yes | System backend | Yes | Yes | Yes | Yes |
| [Diagnostics](libs/diagnostics/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Jobs diagnostics](libs/jobs_diagnostics/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Streaming](libs/streaming/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Asset catalog](libs/asset_catalog/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Protocol / IPC](libs/ipc/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Application host](libs/application/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Game](apps/game/main.cpp) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Editor](apps/editor/main.cpp) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Content tools](tools/cook/main.cpp) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Dependency integration](tests/dependencies/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| [Windows SDK](tests/platform/windows/CMakeLists.txt) | Yes | Yes | Yes | Yes | Yes | Yes | â€” |

Third-party products are built in six independent groups: testing, memory, content/logging,
media, IPC and graphics. They include Debug and Release variants and are retained
for 14 days; vendor binaries themselves are not sanitizer-instrumented. The
[CI design](docs/ci_and_delivery.md) describes reuse, provenance, scheduling and
the distinction between internal build artifacts and deliverable packaging.

## Documentation

The generated [API wiki](https://github.com/ocarizr/atlas-ui/wiki) provides library
and symbol references. PRs validate Doxygen generation; only `main` publishes wiki
updates. Edit source comments rather than generated wiki pages.

| Topic | Guides |
| --- | --- |
| Product | [Scope](docs/scope.md), [architecture](docs/architecture.md), [application hosts](docs/application_hosts.md) |
| MVVM | [Schemas, XML, actions and UI bindings](docs/mvvm.md), [runtime API](libs/mvvm/README.md) |
| Flow authoring | [Atlas graph workspace, typed inspectors, XML recovery and composed runtime preview](docs/editor_flow.md) |
| Editor UX | [Design baseline, behavior/material/workspace studies and implementation issue map](docs/editor_ux.md) |
| Behavior | [Lua sessions, UI events and native jobs](docs/scripting.md), [shared domains and director](docs/scripting_domains.md), [runtime API](libs/scripting/README.md), [Lua development and debugging](docs/lua_development.md) |
| Input | [Actions, contexts and adapters](docs/input.md), [API](libs/input/README.md) |
| UI | [Commands](docs/ui_commands.md), [frame execution](docs/ui_frames.md), [layout](docs/ui_layout.md), [painting and clipping](docs/ui_paint.md), [streamed images](docs/ui_images.md), [input and lifecycle](docs/ui_input.md), [drag-and-drop](docs/ui_drag_drop.md), [API and examples](libs/ui/README.md) |
| Jobs | [Overview](docs/jobs.md), [dispatch](docs/job_dispatch.md), [graphs](docs/job_graphs.md), [scheduling](docs/job_scheduling.md), [callbacks](docs/job_callbacks.md), [measurement](docs/job_workloads.md), [safety](libs/jobs/README.md) |
| Memory and storage | [PMR resources](libs/memory/README.md), [assets](docs/assets.md), [streaming](docs/streaming.md), [streaming API](libs/streaming/README.md) |
| Rendering | [Contracts](docs/renderer.md), [resources](docs/renderer_resources.md), [passes](docs/renderer_passes.md), [recording](docs/renderer_recording.md), [content](docs/renderer_content.md), [render host/readiness](docs/render_host.md) |
| Observability | [Diagnostics and packages](docs/diagnostics.md), [build/capture policy](docs/diagnostics_policy.md), [metrics](libs/diagnostics/README.md#metrics) |
| Development | [Testing](docs/testing.md), [portability/naming](docs/portability_and_naming.md), [source style](docs/source_style.md), [dependencies](docs/dependencies.md), [CI/delivery](docs/ci_and_delivery.md), [API generation](docs/api_reference.md) |

Integration uses `main` through pull requests. Main packages current executable
deliverables; publication additionally requires a strict `vMAJOR.MINOR.PATCH` or
`VMAJOR.MINOR.PATCH` tag whose commit belongs to `main` history.
