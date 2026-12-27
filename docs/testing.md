# Testing and validation

## Discipline

New or corrected production behavior starts with a test that fails for the intended
reason. C++ uses GoogleTest with CMake/CTest. Fixtures, RAII, parameterized and typed
cases share setup without hiding intent. Large serialized scenarios belong in
context-owned XML data files. Generated data has explicit seeds.

Python tests use pytest, function-scoped fixtures, isolated `tmp_path` resources,
plain assertions, specific `pytest.raises` diagnostics and readable parameter IDs.
Cleanup runs after failed assertions and early returns. Concurrent resources stop
and join before referenced memory is released; mutable state is not shared between
tests. Use controlled gates and diagnostic timeouts instead of arbitrary sleeps.

Cover successful behavior, expected errors, boundaries, invariants and cleanup.
Assert forbidden side effects did not occur. Group suites by behavior/context and
keep reusable builders small. Roughly 300 lines is a review signal, not a reason
to fragment cohesive code mechanically.

For a behavior change, record the failing case and command, the observed
failure, then the passing result after the change and after refactoring.
When adding coverage for existing behavior, use a disposable build with one
deliberately broken invariant and confirm the test detects that fault.
Keep the mutation outside the change. A diff containing both tests and
production code cannot establish their order.

## Application journeys

Each row connects a decision to a real consumer. Use the case names as
CTest filters. Review the observable outcome when changing a boundary.

| Journey | Decision and adapter checks | End-to-end evidence |
| --- | --- | --- |
| Author, save and reopen | `document_test.PropertyBindingsKeepLiteralAndHaveIndependentUndo` and `editor_authoring.EditsAndReopensThroughAtlasControls` | `recovery_test.LockedWidgetRecoversModelAndReopensCleanly` binds a saved model, blocks file replacement and checks the original bytes, dirty state, undo and selection. A new owner restores the draft, saves and reopens the bound widget. |
| Editor command through Lua | `tool_commands.project_cannot_escalate_or_invent_commands` and `editor_tools.DispatchesAuthoredToolbarAndReopensProjectTool` | `editor_tools.DeniedProjectCommandCannotReplayAfterReload` rejects a privileged request, remounts the project tool and checks that pointer and keyboard activation each deliver one command. Idle dispatch delivers none. |
| Cook, relocate and run | `plain_bundle.invalidates_previous_output_on_provenance_or_content_change` and `bundle_mounting.refuses_oversized_and_incomplete_candidates` | `atlas_content_tools.runtime` changes Lua without changing file size. After removing the original inputs, the seed updates XP from 7 to 8. Incremental and full packages both reach 11. A missing source leaves no generation. A corrupt manifest or missing member publishes no metadata or frame. `atlas_content_tools.cli` separately exercises the player when built with it. |
| Input through presentation | `input_fixture.KeyboardActivationWaitsForReleaseAndIgnoresRepeats` and `native_input_test.ReplaysSignedPointerAndSemanticKeysInMessageOrder` | `game_input_presentation.KeyboardActivationMatchesScaledPixelsAndSemantics` checks focus, ordered writes, accessibility bounds and WARP readback at 192 DPI. `CloseDrainsAcceptedFramesDuringResizeAndRestore` suspends presentation, restores the surface, closes a full queue and verifies drain, join and payload release. |
| Rebuild a preview | `document_test.PreviewIsIndependentAndFailedReplacePreservesState` and `flow_runtime_test.FailedCancelledAndStaleLoadsLeaveCurrentScreen` | `flow_editor_preview.AppliesGraphThroughSharedStreamerAndKeepsUiAuthoringIndependent` exercises the composition root. `preview_runtime_test.RetiredFocusExitDoesNotNavigateTheReloadedScreen` rejects stale navigation. This covers in-process state. Process interruption and restart depend on [preview lifecycle](https://github.com/ocarizr/atlas-ui/issues/89), [frame transport](https://github.com/ocarizr/atlas-ui/issues/90) and [recovery](https://github.com/ocarizr/atlas-ui/issues/91). |

After a full [Windows build](windows_development.md#build-profiles), run
these suites in Debug and Release. Each label has its own discovery check.

```powershell
foreach ($config in 'Debug','Release') {
    foreach ($label in 'editor','game','tools','editor-flow','ui-content','ipc') {
        ctest --test-dir build/windows-msvc -C $config -L "^$label$" --no-tests=error --output-on-failure
        if ($LASTEXITCODE) { throw "Failed $config $label" }
    }
}
```

[CI](../scripts/ci/suite_evidence.py) also checks the JUnit results for
required case names. A skipped or missing case fails its selected suite.
Portable builds retain the package, wire and Flow contracts and exclude
native window and editor automation. The frozen v1 session bytes in
`protocol_tests.reads_version_one_session_bytes` detect field renumbering.
They do not exercise a live preview connection.

Count dependency installation, gRPC stub creation and the Lua fixture smoke
under their `compatibility-*` labels. Report benchmark probes separately
from application assertions. Hidden windows and WARP exercise message replay
and pixel output. Record physical DPI changes, Narrator and usability
[walkthroughs](editor_accessibility.md) separately on an interactive desktop.
The [editor UX baseline](https://github.com/ocarizr/atlas-ui/issues/206)
and [device simulation](https://github.com/ocarizr/atlas-ui/issues/93)
require their own validation. The [scene workflow](https://github.com/ocarizr/atlas-ui/issues/254)
is outside the current [viewport scope](scope.md).

## Maintenance cadence

The [Release cost comparison](migration_costs.md) records the workloads,
local budgets and remaining memory and scheduling risks. Repeat the same
inputs when changing these contracts.

Start a review after ten integrated tasks and finish it by the fifteenth.
Review ABI, allocator, scheduler, VM or toolchain changes as they land.
Keep a local record of base and final commits, changed contracts, failure
evidence, skipped checks, cost comparisons and residual risks with owners.
For each delivery, compare the documented behavior with the current entry
points and tests. Link validation alone cannot detect obsolete claims.

## Available checks

Component validation includes Debug/Release tests, formatting/documentation,
clang-tidy, MSVC analysis, ASan and line/branch coverage as configured in
`.ci/components.yaml`. SDK-free checks prove portable contracts on the supported
Windows host. Native WARP tests inspect real pixels and exercise lifecycle/pressure;
hardware benchmarks are separate measurements.

Every owned GoogleTest registration gives the listing process an explicit
30-second discovery budget. This covers process startup,
registration, list output and exit on hosted Windows runners, including instrumented
builds. Individual execution limits remain separate: diagnostics cases have 20
seconds and renderer-jobs/renderer-content cases have 60 seconds. The discovery-policy
regression guards every registration, including application tests, against CMake's
five-second default. It also configures representative actual CMake targets and
checks their generated discovery commands and separate case limits.
Set `DISCOVERY_TIMEOUT 30` on each `gtest_discover_tests` call; its
`PROPERTIES TIMEOUT` value limits individual execution and does not extend discovery.
Discovery failure occurs before test execution and must not be reported as a failed
assertion or a passing suite.

No approved universal coverage percentage or production frame-time budget exists.
Coverage does not prove assertion quality or race freedom. Windows native LLVM
ThreadSanitizer is unavailable; stress tests, declared-access checking, ownership
rules and static analysis are not equivalent dynamic race detection.

The generic jobs benchmark, recording benchmark and renderer readiness probe
separate timing from instrumented allocation/trace runs. Report configuration,
hardware, inputs, limits and exclusions. Small synthetic results do not establish
production UI, media or cold-storage throughput.

Follow [Windows checks](windows_development.md),
[source style](source_style.md),
[CI contracts](ci_and_delivery.md) and [Contributing](../CONTRIBUTING.md).
Delivery acceptance and unresolved measurements live in
[issues](https://github.com/ocarizr/atlas-ui/issues), rather than this guide.
