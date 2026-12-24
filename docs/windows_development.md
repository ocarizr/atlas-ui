# Windows development

The presets select `ATLAS_TARGET_PLATFORM=windows`. Native storage adapters are
compiled privately into the streamer; `windows-portable` keeps that target but
sets `ATLAS_BUILD_WINDOWS_INTEGRATION=OFF` to exercise the SDK-free reference
implementation. Reserved platform names are not validated support. See the
[streamer platform and memory contracts](../libs/streaming/README.md).

## Prerequisites

- Windows x64 and Visual Studio 2022 Desktop development with C++, Windows SDK and ASan component.
- CMake 3.25+, Ninja and LLVM tools: clang-cl, clang-format, clang-tidy, llvm-profdata and llvm-cov.
- Git, PowerShell 7 and Python 3.12 for CI tooling; install `scripts/ci/requirements.txt` in a local environment.

Source formatting uses the pinned clang-format/Ruff tools installed with those
requirements, independently of the compiler's bundled formatter. Follow the
[style/documentation commands and IDE setup](source_style.md).

Run the Atlas initializer in the PowerShell session used for configure, build and
test. It selects the installed VS 2022 default MSVC toolset explicitly, initializes
the x64 compiler, headers and libraries together, and prints the selected MSVC,
Windows SDK and clang-cl versions. VS preset builds use the same VS instance,
toolset and SDK. Keep the matching ASan runtime DLL discoverable when executing
instrumented binaries outside the debugger.

## Build profiles

```powershell
. ./scripts/initialize_toolchain.ps1
./scripts/bootstrap_dependencies.ps1
cmake --list-presets=all
cmake --preset windows-msvc
cmake --build --preset windows-debug
cmake --build --preset windows-release
ctest --preset windows-debug
```

| Configure preset | Purpose |
| --- | --- |
| windows-msvc | MSVC Debug/Release and native debugging |
| windows-asan | AddressSanitizer, symbols, no /RTC, incremental linking or Edit and Continue |
| windows-analysis | MSVC /analyze |
| windows-clang | clang-cl with Ninja Multi-Config |
| windows-tidy | clang-tidy integrated with compilation |
| windows-coverage | LLVM source-based coverage |
| windows-portable | Portable foundation with Windows SDK integration disabled; validated on Windows |

Builds live under `build/<preset>`. Local overrides use untracked `CMakeUserPresets.json`. Owned targets call `atlas_configure_target(name)` and tests use `atlas_configure_test(name)`; each library also declares public requirements and dependencies. Do not impose project warnings on third parties.

Owned test targets have component CTest labels. CTest fails if a selected component has no tests. Game/editor display generic clipped UI panels and textured rows; no authoring editor service is implemented. When the MSVC toolset or SDK changes, use a new build directory or reconfigure with `cmake --fresh --preset windows-msvc` in the initialized session. The first dependency build downloads/builds Debug and Release packages. Later profiles reuse compatible archives from the binary cache.

Atlas Windows presets and the CI dependency producer use an overlay for
`x64-windows` that selects the same MSVC and SDK versions as the initializer.
Normal manifest installation can rebuild stale packages. With manifest
installation disabled, configure requires matching `atlas-toolchain.txt`
metadata from the dependency install. To reuse a local prefix offline, point
`VCPKG_INSTALLED_DIR` at an Atlas manifest installation already produced with
that toolchain. An older or unversioned prefix must go through manifest
installation before offline reuse.

## Style and analysis

Run Python tooling tests locally with `python -m pytest`. `pytest.ini` enables strict configuration/marker checking, importlib-based collection, warnings as errors, and automatic temporary-directory cleanup. Use `python -m pytest --junitxml=reports/pytest.xml` for the same XML report produced by CI.

```powershell
./scripts/check_format.ps1
./scripts/check_format.ps1 -Fix
clang-tidy --verify-config
cmake --preset windows-tidy
cmake --build --preset windows-tidy
cmake --preset windows-analysis
cmake --build --preset windows-analysis
```

Formatting uses explicit Allman braces, four spaces for C++/Python, two for Protobuf,
and a 100-column target. The shared tool checks registered tracked/unignored owned
sources, documentation and control-block spacing, excluding external/generated
code. `-Component` and `-Path` limit scope; `-ClangFormat` may select another path
to the same pinned version. An empty selection is reported as no formatting work,
not a completed code-quality audit. See the [complete style guide](source_style.md).

clang-tidy needs actual compiler includes/defines. Ninja exports compile commands. Selected diagnostics fail the check; suppressions need a concrete reason. Keep tool versions aligned between local use and CI.

MSVC analysis excludes imported external headers through `/analyze:external-`. Owned code remains analyzed with warnings as errors. Test targets alone disable C6326 because GoogleTest assertion macros expand constant comparisons at their call sites. clang-tidy receives the target's exception mode explicitly.

## Sanitizers

MSVC [ASan](https://learn.microsoft.com/en-us/cpp/sanitizers/asan?view=msvc-170) is supported on Windows x86/x64. Its [limitations](https://learn.microsoft.com/en-us/cpp/sanitizers/asan-known-issues?view=msvc-170) include incompatibility with /RTC, incremental linking and Edit and Continue. ASan does not detect data races.

The pinned vendor archives use their normal non-ASan ABI. The ASan profile disables MSVC vector/string container annotations consistently in owned targets to avoid annotation-ABI link mismatches with those archives. Atlas code remains memory-instrumented, but accesses within a container's allocated capacity may not receive container-overflow diagnostics, and vendor internals are not fully instrumented. A fully sanitized dependency build is a separate future profile.

```powershell
cmake --preset windows-asan
cmake --build --preset windows-asan
ctest --preset windows-asan
```

Native Windows is absent from the [LLVM ThreadSanitizer platform list](https://clang.llvm.org/docs/ThreadSanitizer.html). No TSan preset is offered; requesting it produces an explicit error. Linux/WSL is not required for the currently supported Windows validation. Other platforms remain architectural extension points, not validated releases. Ownership rules, static analysis, dependency tests and stress help, but leave a real dynamic race-detection gap.

## Coverage

Use a clang-cl build separate from ASan. LLVM instrumentation produces per-process/module profiles; merge them with llvm-profdata and report lines/branches with llvm-cov. Follow the [LLVM coverage workflow](https://clang.llvm.org/docs/SourceBasedCodeCoverage.html).

```powershell
cmake --preset windows-coverage
cmake --build --preset windows-coverage
ctest --preset windows-coverage
```

The local test preset writes `build/windows-coverage/%m-%p.profraw`. Component CI uses a separate per-run directory, merges fresh profiles, includes the selected native test executables and retains a text report. The registered foundation targets use this path. Never publish stale results as current coverage.

## Validation scope

The native suites cover jobs, streamer memory/file/bundle ranges and lifecycle, generated protocol, linked dependencies and entry points. A media integration test decodes streamer-provided Opus bytes on a CPU job. D3D12 uses WARP; XAudio2 initialization does not claim audible playback. Application smoke paths are headless. CI tooling has separate pytest regression tests for impact selection, release gating and assets. Complete UI and media playback remain separate validation scopes.

PR validation splits clang-tidy and MSVC analysis by affected component and
groups other functional builds by profile. Each selected CTest label runs
separately. When the renderer is affected, a focused clang-cl Release job
builds its dependencies and runs the renderer label with `ATLAS_PROFILING=off`.
The default `ATLAS_PROFILING=auto` enables instrumentation in Debug and disables
it in Release. Use `-DATLAS_BUILD_BENCHMARKS=OFF` to omit benchmark targets and
probes locally. Delivery validates separate component products. Both workflows
restore version/ABI-keyed vendor products. Consumer CMake uses
the bundled vcpkg helpers with manifest installation disabled. Main packaging
assembles the validated Release applications without rebuilding them. Normal
local full configure may still install missing manifest packages. See
[cold-build cost and recovery](ci_and_delivery.md#cold-build-cost-and-cache-recovery).

See [CI and delivery](ci_and_delivery.md) for selective builds, packages and release rules.

## Shipping executable literals and symbols

The Windows delivery pipeline enables `ATLAS_SHIPPING_BUILD` for its Release
application products. For a local build, configure the Windows preset with
`-DATLAS_SHIPPING_BUILD=ON` and build the Release configuration. The shipping
Windows executables link with `/DEBUG:NONE` to omit symbol debugging information.
Use a developer build for debugger symbols. Release PR validation enables
`ATLAS_PROTECT_EXECUTABLES` to run the same executable checks alongside the
Lua development tools and their tests.

Game and editor launchers use `ATLAS_RUNTIME_LITERAL("text")` for selected
startup messages, errors and titles. The public helper in
`<atlas/application/runtime_literal.hpp>` returns an owning `std::string` and
preserves embedded null bytes. Consumer launchers can use it for narrow literals
in runtime expressions. The shipping target stores those literals encoded and
decodes them at their point of use. Use ordinary literals for shared protocol
and resource identifiers or expressions that require compile-time text.

Literal obfuscation makes a static string scan less revealing. A debugger can
still recover strings while the process runs. Windows import and export names,
C++ RTTI and vendor-provided resources may remain visible. Protected bundle
payloads use the separate [authenticated encryption profile](asset_bundle_encryption.md).

## C++ migration

Run `python -m scripts.ci.check_repository` with a current `origin/main`.
The baseline is its merge base with HEAD. PR quality supplies the exact base
commit through `ATLAS_MIGRATION_BASE`. Set that variable to a fetched commit
when reproducing a PR. Each merged reduction lowers the next baseline.

The check compares owned source and header lines, including untracked inputs
and C++ templates such as `cmake/director_source.hpp.in`. It rejects added
`dynamic_cast`, `dynamic_pointer_cast`, `typeid`, exception syntax, exception transport and GoogleTest
throw assertions even when another site disappears. It also compares counts
per token for each matching owner in [.ci/components.yaml](../.ci/components.yaml),
including changes to path ownership. A shared file counts once per owner.
An edited line retaining debt can require conversion. Comments, quoted text
and raw literals do not introduce sites. This lexical check sees inactive
branches and identifiers, cannot expand macros or infer implicit throws, and
cannot distinguish identical lines preserved by a diff.

### Runtime type information

Atlas compiles owned C++ targets with private `/GR-` on MSVC and clang-cl,
including tests, applications, tools, scripting variants and benchmarks.
Standalone jobs, diagnostics and jobs-diagnostics builds use the same flags.
Virtual dispatch, templates and RAII remain available.
Do not use RTTI to inspect objects crossing the library boundary,
even in clients that enable RTTI. Installed targets retain public C++20
requirements and leave the client's RTTI mode alone.

In a repository build, the target helper force-includes a build-tree guard
for C++ only. The compiler must clear `_CPPRTTI` and `__GXX_RTTI`, and Clang
must report `__has_feature(cxx_rtti)` as false. This catches later overrides.
With testing enabled, configuration also compiles a positive control and
requires separate RTTI diagnostics for a polymorphic downcast and a polymorphic
`typeid` expression. MSVC emits C4541 under `/GR-` and `/WX` makes it fatal.
The inventory checks helper coverage and rejects exported RTTI options.
Resource files, imported libraries and the generated `atlas_protocol` library
keep their own settings. Owned IPC clients compile against the generated headers.

GNU-style drivers use `-fno-rtti`. On the experimental Windows clang++ driver
targeting the MSVC ABI, GoogleTest targets use `-Xclang -fno-rtti-data`, the
equivalent of clang-cl `/GR-`. This preserves the static type information
required by the Microsoft STL for GoogleTest's unconditional `std::any`
printer. Clang can still define `__cpp_rtti` in that mode. Both flag sets
must pass the same compile checks. The supported Clang presets use clang-cl.

### Exception handling

The following targets compile with exception handling disabled.

- Catalog validation, [asset crypto](asset_bundle_encryption.md#c-consumer-migration)
  and the [accessibility channel](accessibility.md#ownership-and-frame-integration).
- Tests for result, Windows API compatibility, asset crypto, accessibility,
  accessibility host, memory, vendor dependencies and IPC.
- The [checked memory allocation benchmark](../libs/memory/README.md).

The memory library still implements the standard throwing PMR interface.
The interactive accessibility walkthrough, native adapter, XML fixture
generator and benchmarks calling throwing APIs retain their failure handlers.
Generated protocol sources keep their upstream compiler settings.

In a leaf directory containing only converted Atlas targets, call
`atlas_exception_free_directory()` before configuring the targets. This
removes CMake's inherited `/EHsc` locally. In a mixed directory, call
`atlas_mixed_exception_directory()` before declaring targets and pass
`NO_EXCEPTIONS` to `atlas_configure_target` or `atlas_configure_test` for
converted targets. The helper restores an inherited `/EHsc` only for
targets that still need it. The private C++ option is `/EHs-c-` on MSVC and clang-cl or
`-fno-exceptions` with a GNU-style driver. A forced header rejects
`_CPPUNWIND`, `__EXCEPTIONS`, `__cpp_exceptions` and Clang's
`cxx_exceptions` feature after all options have been applied.

MSVC can still compile a bare throw. Run the configured source inventory
before the build, as CI does. It rejects exception syntax, transport and
throw assertions in converted targets and their reachable owned headers.
The report records `exceptions` as `disabled`, `pending` or `generated`.
The inventory follows literal includes. It cannot prove that a vendor call
or an allocation will never unwind.

Use a separate build directory for strict validation. The following
example requires every configured owned target to have the policy.
Applying the option to the full project will reject pending targets.

```powershell
cmake --preset windows-msvc -B build/strict -DATLAS_REQUIRE_NO_EXCEPTIONS=ON '-DATLAS_COMPONENTS=result;windows;asset-crypto'
python -m scripts.ci.cpp_inventory build/strict Debug
cmake --build build/strict --config Debug
ctest --test-dir build/strict -C Debug --no-tests=error --output-on-failure
```

MSVC's GoogleTest message formatting and chrono headers instantiate
handlers that trigger C4530 without unwinding. The converted MSVC test
harnesses, accessibility library and memory benchmark set `_HAS_EXCEPTIONS=0`
privately. Generated IPC, vendor packages and installed consumers retain
their own STL settings. Check [dependency compatibility](dependency_compatibility.md)
before extending this policy.

### Configured inventory

After configuring, inspect the same inventory that component CI generates.

```powershell
python -m scripts.ci.cpp_inventory build/windows-msvc Debug
python -m scripts.ci.cpp_inventory build/windows-portable Debug
```

Open `cpp_inventory_Debug.json` in each build directory. Look up a target under
`targets` for its category, component, direct sources, reachable owned files,
public headers and token counts. CMake supplies resolved sources and include
paths. Literal includes are followed recursively, including conditional ones.
The report lists generated sources, vendor inputs, imports and directly included
installed headers separately. Installed copies carry no extra debt. Use
`file_debt` and `owners` to find the original header or platform implementation and every
responsible component. Helper targets inherit their CMake directory owner
when absent from the CI entry points. Review `outside_configuration` for other
profiles, templates and missing registrations. The source check covers these
files independently. Embedded projects retain their own build policy.

| Target or owner | Why existing sites remain | Removal step |
| --- | --- | --- |
| Asset catalog, diagnostics and memory | Validation, PMR and vendor adapters still throw | Use typed errors, [bounded reservations](../libs/memory/README.md#recoverable-reservations) and [emergency reporting](../libs/diagnostics/README.md#emergency-memory-reports) before publishing state |
| Jobs and jobs diagnostics | Workers transport failure to waiters | Preserve completion, ordering and cleanup with explicit results |
| Streaming and bundles | Partial reads and rejected content require rollback | Propagate typed cipher, read and validation failures through consumers |
| Window, render host and renderer family | Native calls can fail during frame or device transitions | Prove resource release and frame recovery on each failure |
| MVVM, scripting, input, accessibility, localization and UI | Callbacks and updates can reject state | Convert boundaries before composition, content and editor flows |
| Application, editor, game, tools and benchmarks | Clients report upstream failures | Convert after their dependencies and verify exit behavior |
| Tests and compatibility hosts | Assertions and fixtures exercise throwing contracts | Replace alongside each contract with cause, state and cleanup assertions |

### Compatibility checks

The [dependency matrix](dependency_compatibility.md) identifies the checks and
remaining risks for each adapter. After building the selected components, use
separate filters. CI runs each selected label with empty discovery treated as
an error.

```powershell
ctest --preset windows-debug -L '^compatibility-' --no-tests=error
ctest --preset windows-debug -L '^(ipc|scripting)$' --no-tests=error
```

The dependencies component owns four vendor checks under
`compatibility-dependencies`. IPC retains its protocol checks and isolates stub
creation under `compatibility-ipc`. Scripting runs the three Lua fixture cases
under `compatibility-lua` in a separate [JUnit report](lua_development.md).
