# Continuous integration and delivery

## Pull request validation

`pr.yml` starts Doxygen and impact planning in parallel. The plan starts quality
checks, one formatting job and the required vendor producers. Native validation
starts after those checks succeed. The stable **PR validation** gate requires
every selected job to succeed, including the vendor and native matrices.
Documentation-only plans can omit both matrices.

Repository quality compares C++ migration sites with the PR base SHA, including
changes outside the native build matrix. Each component build also produces a
[configured target inventory](windows_development.md#cpp-migration). Compatibility
labels run separately with nonempty discovery. LLVM collects profiles and discovers
executables separately for each group. Atlas behavior writes `coverage/report.txt`
and compatibility checks write `coverage/compatibility/report.txt`. A smoke-only
job produces just the latter. CI retains both when present. Each PR report
also lists covered and total changed lines and branch outcomes for files
observed by LLVM. It separates libraries, applications, tools, benchmarks
and test harnesses. Generated and vendor inputs are outside this comparison.
An absent file or a zero denominator supplies no coverage evidence.

The inventory checks configured Atlas links against both the compiled
prerequisite graph and the impact graph. New Lua and HLSL files require
component owners even under asset directories. Benchmark code follows
the same naming and platform boundaries as other owned sources.

Native configuration [checks RTTI](windows_development.md#runtime-type-information)
with the selected compiler. Each owned C++ compilation checks the final macro
state. Tooling tests also install the standalone jobs library and run clients
with all four RTTI and exception mode combinations. The clients without
unwinding use the execution and result headers. Scheduler submission still
requires unwinding. The [exception policy](windows_development.md#exception-handling)
also checks converted targets and their private compiler options.
When localization is selected, quality
also runs the installed [catalog validation](localization.md#read-only-validation)
test. It builds the isolated validator and C++20 consumer with exceptions and
RTTI disabled on MSVC and clang-cl. Positive compile controls accompany
discarded-result probes for value and void returns.

Each native job owns one compiler preset and configuration. It configures CMake
once and builds the `atlas_validation` target once with up to four parallel build
workers. CMake schedules shared link prerequisites inside that build tree.
Debug, Release, ASan, LLVM coverage and portable builds each group the affected
targets in one job. The `windows-analysis` and `windows-tidy` profiles each
schedule one independent job per affected functional component. For example,
the editor and game can run clang-tidy concurrently. Each job runs its selected
CTest labels separately with `--no-tests=error` and `--stop-on-failure`.
A failed matrix job cancels its remaining siblings. The native job timeout is
150 minutes, including up to 30 minutes to restore vendor inputs.

If Ninja reports a single failed executable output with a Windows sharing
violation, the coverage profile retries the incremental build once with one
build worker. Visual Studio PR builds (MSVC, ASan and analysis) use the same
retry when MSBuild reports a single access denial during executable DLL
deployment by `vcpkg z-applocal` (MSB3075, exit code 5). Portable PR builds
also retry once serially when Ninja reports a single access denial on an
executable link command ending in `vcpkg z-applocal` for that same output.
Other build errors and mixed failures stop immediately. The original
diagnostic stays in the log.
Configuration and tests run once. A failed retry stops validation before CTest.

For a global change the current map schedules 38 jobs for each static analyzer,
five grouped builds and the targeted renderer build, for 82 native jobs. Independent runners can repeat
compilation of shared link dependencies. Measure elapsed time on hosted runners,
including vendor preparation, queueing and the slowest job.

PRs enable benchmarks for the MSVC Release profile only. A change confined
to the jobs benchmark still schedules this profile. Other PR profiles omit
targets ending in `_benchmark`. Local builds and delivery enable benchmarks
by default. Register new benchmarks in `cmake/atlas_benchmarks.cmake` and
keep their targets in the component map.

The tooling job deselects the three compiled probe groups. After CTest,
the MSVC Release build runs the selected jobs, UI readiness and renderer
pytest contracts against the products in that build tree. Missing binaries,
missing required cases and skips fail the probe run. CTest also checks the
JUnit results of the selected Lua, debugger, editor tool and content CLI
contracts. The portable profile omits Windows integration cases.

The dependency heartbeat reports quiet periods every 30 seconds. The
dependency command and each build attempt have a 100-minute deadline.
CTest has a 20-minute limit per invocation. Version queries for Lua tools
have 15 seconds. The workflow and individual test limits still apply.

Pull requests also require independent Doxygen reference generation, without wiki
credentials. The separate `documentation.yml` workflow generates and publishes
the API wiki on `main`, independently of package/release jobs. Its reusable build,
temporary transfer artifact, synchronization policy and retry procedure are
described in [API reference and wiki](api_reference.md).

## Delivery component pipelines

Main and tag delivery use `reusable_validation.yml` to build each component
and profile separately. Each component waits for its own vendors and compiled
Atlas prerequisites. A failed or cancelled producer blocks its consumers.

```mermaid
flowchart LR
  plan --> quality
  plan --> formatting[Per-component source style/docs]
  plan --> testing[GoogleTest product]
  plan --> media[Media product]
  plan --> transport[gRPC / Protobuf product]
  plan --> content[Content / logging product]
  plan --> allocator[Memory product]
  allocator --> memory[Memory library]
  testing --> memory
  testing --> jobs
  testing --> result
  result --> jobs
  result --> memory
  result --> localization
  result --> scripting
  result --> mvvm-content
  result --> ui-content
  result --> renderer
  result --> render-host
  result --> renderer-content
  localization --> ui_text[UI text]
  ui_text --> editor
  jobs --> streaming
  media --> streaming
  testing --> ipc
  transport --> ipc
  jobs --> application
  streaming --> application
  ipc --> application
  content --> application
  memory --> application
  memory --> memory_integration[Memory consumer checks]
  diagnostics --> memory_integration
  streaming --> memory_integration
  application --> game
  application --> editor
  application --> tools
```

The diagram highlights the independent paths; the declarative workflow also wires
testing/content/media integration and Windows SDK checks. All jobs currently run
on Windows. Runner concurrency limits can still queue runnable work. A component's
profile matrix finishes before its downstream component pipeline starts; profiles
within each matrix run independently. This removes the global gRPC barrier without
claiming unlimited runner capacity or a completely asynchronous scheduling graph.

Component/profile rows normally have a 45-minute job limit. The editor's
`windows-tidy` row has an 80-minute limit, declared in `profile_timeouts` in the
component map: restoring the cold IPC product can take about 19 minutes before
native validation starts. Input restoration is bounded to 30 minutes and the
build/test/export step to 45 minutes, leaving five minutes for setup and publication
in this exceptional row. Other rows retain their 45-minute overall limit. The
required gate still fails if any selected component is cancelled or times out.

| File | Responsibility |
| --- | --- |
| `pr.yml` | Profile builds, vendor matrix and required `PR validation` status |
| `delivery.yml` | Main validation/packaging and strict version-tag publishing |
| `reusable_plan.yml` | Change impact, formatting contexts, component prerequisites and vendor identities |
| `reusable_validation.yml` | Delivery component/vendor dependency graph and final gate |
| `reusable_quality.yml` | Global assets, repository/tooling checks, analyzer configuration and workflow lint |
| `reusable_format.yml` | One tool installation for every selected formatting and documentation context |
| `reusable_dependencies.yml` | Recover or prepare one compiled third-party product |
| `reusable_build.yml` | Validate and export one delivery component per profile |
| `reusable_package.yml` | Assemble validated Release applications; no compilation |
| `setup_ci` / `restore_inputs` actions | Shared tooling and exact compiled-input recovery |

Actions are pinned to commit SHAs. Validation tokens have `contents: read` and
`actions: read`; only tagged publishing receives `contents: write`. PRs use
`pull_request`, never a privileged PR trigger. Keep `PR validation` required in
branch protection; CODEOWNERS alone does not enable protection or approvals.

## Change impact and build contracts

`.ci/components.yaml` declares paths, change-consumer edges (`depends_on`), real
compiled prerequisites (`build_requires`), vendor groups, targets and CTest labels.
The planner selects changed components and transitive consumers, then includes
the libraries needed to link them. Editor-only changes do not select atlas_game.
Each PR job separates affected components from unchanged prerequisites.
Only the latter can use trusted main products. A cache miss adds the prerequisite
and its tests to the same build as its consumers.

In a static analysis job, affected prerequisites already have their own jobs.
The planner lists these under `build_only`. CMake builds those libraries from
the PR sources for linking, with analysis disabled only inside their library
directories. Their own jobs perform analysis and run their tests. The required
gate covers the entire matrix.

Formatting selects direct source owners independently of build-consumer expansion.
Shared formatter-policy changes recheck every populated formatting context; an
unmapped owned source fails planning. See the [source style contract](source_style.md)
for CLI/IDE commands, reference comments and required-gate behavior.

Documentation-only changes start no native compilation. Shared build/tool changes
are conservatively global. Unmapped C++/Protobuf sources fail planning. Contexts
with no implemented targets produce no pretend builds. `windows-portable` omits
the Windows component and disables native SDK integration. Zero discovered tests
is an error. Affected components and their transitive consumers get Debug, Release,
ASan, analysis, clang-tidy and coverage checks, plus the portable profile where
applicable. Unchanged prerequisites with compatible prevalidated products skip
these repeated checks, including clang-tidy. Consumer validation remains
conservative; this policy does not infer contract compatibility from file suffixes.

CMake's `ATLAS_COMPONENTS` configures the requested components and their actual
prerequisites. Only requested components register tests. CI imports external
prerequisites from `ATLAS_PREBUILT_ROOT`. Missing required imports fail before
configuration. Local full builds remain the default when no component
selection is specified. Update both the CMake prerequisite declarations and the
CI mapping when adding a real library/application; regression tests compare them.

## Compiled dependency products

`.ci/dependencies.yaml` partitions the pinned vcpkg manifest:

| Product | Direct packages | Consumers |
| --- | --- | --- |
| testing | GoogleTest | Library and native integration tests |
| memory | mimalloc | PMR memory resources and application/consumer integration |
| content | EnTT, pugixml, yaml-cpp, libyaml | Dependency tests and configuration parsing |
| media | dav1d, libwebm, Opus | Streamer media tests and dependency tests |
| ipc | gRPC, Protobuf | Protocol and application consumers |
| graphics | DirectX Shader Compiler | Windows SDK integration tests |

A product contains installed Debug/Release libraries, runtime DLLs, headers,
code-generation tools, CMake metadata, notices and the pinned vcpkg CMake helpers.
It is named `vendor-<group>-<identity>` and retained for **14 days**. This is Actions
storage, not a release or public package feed; access follows repository/Actions
visibility and is not a separate private storage service.

Artifact discovery retries transient GitHub API responses (429, 500, 502, 503,
504), connection errors and timeouts up to four attempts, with 1/2/4-second
backoff and a 60-second request timeout. Retry messages contain no credentials.
Permanent HTTP errors fail immediately; exhausted retries preserve the original
error rather than reporting a cache miss or triggering unnecessary recompilation.

See GitHub's [artifact storage documentation](https://docs.github.com/en/actions/tutorials/store-and-share-data)
and [download access rules](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/download-workflow-artifacts).

The identity covers the selected manifest entries, registry baseline/configuration,
applicable overlay patches, artifact schema, MSVC toolset, Windows SDK, LLVM and
triplet. Unchanged versions can still require new binaries after a toolchain or ABI
policy change. Bump the schema/identity policy when changing producer build flags.
Application source changes do not invalidate vendor products.

The IPC vendor product supplies the pinned OpenSSL binaries to both gRPC and
bundle encryption. Components that use bundle crypto restore this product
for OpenSSL. Their compiled prerequisites still follow the declared Atlas
library dependencies. Independent vendor trees can produce different bytes
for the same DLL, so keep OpenSSL in one product and retain the merge check
for conflicting files.

Each producer looks up an exact, unexpired product from a successful producer job
in a **main push** of `delivery.yml` in this repository. It never trusts products
from another PR/fork. A main producer can be reused while unrelated validation is
still running. Lookup paginates artifacts; unavailable/expired products are rebuilt
only for that group. Cross-run downloads use the read-only workflow token and run ID.
A producer verifies either the recovered product or the fresh build, then uploads
it into the **current workflow run** before publishing its run ID. Every downstream
consumer downloads this current-run copy, with a fresh 14-day retention period.
This prevents an older main artifact expiring or disappearing between successful
recovery and a later consumer's restore step. Reuse still avoids recompilation;
each workflow pays the upload/storage cost of its verified dependency copies.
An unsuccessful verification or upload prevents the producer from publishing an
output and keeps its consumers skipped.

### Cold-build cost and cache recovery

Cold gRPC compilation remains expensive: the observed first successful hosted run
spent approximately 54 minutes on gRPC, 12 on Protobuf and 5 on OpenSSL. Artifact
reuse avoids repeating that work while compatible products remain available.
Delivery components without IPC can proceed during a cold IPC build. A PR that
needs IPC waits for that group before starting its profile builds.
No fixed end-to-end speedup is claimed before measuring the new hosted workflow.

Producer jobs have 140 minutes, with a 110-minute install-step limit and time left
for saving diagnostics/partial binary archives. Output includes native-build
heartbeats. Binary archives are a secondary recovery layer for cold/expired
products; vcpkg checks their package ABI. Hard cancellation may prevent final saves.

Consumers compose only their required installed products, rejecting conflicting
files and using hard links where supported. The bundled toolchain selects the
correct Debug/Release imports; **`VCPKG_MANIFEST_INSTALL=OFF`** prevents package
installation or source compilation in component jobs. Temporary composed trees
live through configuration, compilation, tests and export, then are cleaned up.

## Atlas products inside a delivery run

Library producers export relocatable CMake targets, archives and public/generated
headers. Consumers import these targets instead of recompiling prerequisites.
Owned artifact names include component, profile, configuration and revision;
downloads use the current workflow run, and provenance records verify all of these
fields plus the run ID. Debug/Release, sanitizer and compiler-profile products never
mix. These current-run products are retained for one day.
If these short-lived products expire, rerun the full validation rather than only
a downstream failed job, so its producers generate fresh same-run link inputs.

### Trusted prevalidated prerequisites

Main push producers also retain `owned-trusted-<component>-<profile>-<configuration>-<identity>`
products for 14 days. Discovery accepts only this repository's `delivery.yml` main
push runs with a successful exact component/profile job. PR, fork, tag, failed or
unfinished producer jobs cannot supply reusable products. An unrelated job failing
does not invalidate an already successful producer. Artifact and job catalogs are
paginated; downloads select the exact immutable artifact ID and source run.

The identity covers owned implementation, tests, public headers and generation
inputs, transitive behavioral/link dependencies, vendor identities, shared build
and validation policy, MSVC/LLVM/SDK, CMake/Ninja/clang-tidy versions, build version,
profile and configuration. Presets and CMake policy include runtime ABI and
instrumentation settings. Every installed file, including generated headers, has
a payload digest. Keep generation inputs under the registered ownership paths and
update the identity schema when changing compatibility rules.

Recovery checks the original run/revision/profile metadata, identity and entire
installed payload before copying it into a fresh product directory with current-run
provenance. Each PR job batches exact artifact IDs from the single main run
with the most matching candidates. The runner imports verified products locally.
Products from other runs, missing or expired artifacts and rejected payloads
fall back to a local build and tests. API authorization errors and exhausted
discovery retries fail the job. Shared CMake/CI changes select all components.

PR coverage combines the tested executables in one `coverage-pr` report. Delivery
retains one report per component. Reports can include exercised imported library
code. Coverage and ASan do not establish race freedom;
vendor binaries retain their normal non-ASan ABI. Native Windows TSan is unavailable.

## Assets and delivery

Assets require `assets/manifest.xml` when files exist. Validation checks XML syntax,
unique IDs/paths, mapped existing files, containment and declared dependencies.
DTD/entity declarations are rejected. Empty assets need no invented inventory.
UI/ViewModel schemas are not implemented.

PRs validate without exporting Atlas products, packaging or publishing.
Main pushes run full validation and assemble the four already
compiled **MSVC Release** applications, runtime DLLs, docs, an XML version manifest
and notices. Duplicate package paths must have identical contents. Packaging
verifies run/revision/configuration provenance and creates ZIP/SHA256 artifacts
without another native build. Game/editor also provide native graphics demonstrations;
the content-tool entry points remain placeholders.

Each application product needs exactly one `<component>.yaml` provenance record.
The accompanying `<component>.reuse.yaml` payload-hash manifest is separate cache
metadata; it does not count as provenance. Neither metadata file enters the ZIP.

Only `vMAJOR.MINOR.PATCH` or `VMAJOR.MINOR.PATCH` tags qualify for publishing; no
leading zeros, suffixes or partial versions. The gate peels annotated tags, verifies
the checkout and membership in `origin/main` history, and rejects side-branch tags.
The tag run validates its exact commit and packages its own Release products.
Publishing downloads that run's package and uses `gh release create --verify-tag`;
it does not create tags or overwrite releases. Standard SemVer applies.

Local CMake/pytest/actionlint checks cannot prove artifact-service permissions,
retention settings, hosted concurrency or hosted timing. Hosted runs provide that
evidence; local workflow checks do not establish hosted performance.


## Job contract instrumentation

`atlas::jobs` exports its job-sanitizer configuration to linked consumers.
The default AUTO mode enables live declared-access checking in all Debug component
profiles, including imported same-run jobs products; Release disables that tracking.
No source scan or IDE plugin is required. Tests execute the instrumented runtime.
Ranges declare chunk accesses automatically; arbitrary shared pointers/storage need
explicit scopes. Review reported errors/warnings in consumer tests; false-sharing
warnings are heuristic and do not fail jobs automatically. The
[jobs package guide](../libs/jobs/README.md) describes ON/OFF overrides and limits.


## Scheduler reference benchmark

During delivery, the `jobs-benchmark` component imports compiled jobs and uses the small testing
vendor product for the pinned build toolchain. It validates smoke/empty/error/help
paths on each configured profile, without timing assertions. Its executable is
retained as a development product and does not enter application release packaging.
Phased reference sources are also owned by jobs because the native jobs suite uses
them. See [benchmark methodology](job_workloads.md).
