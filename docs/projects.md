# External projects

An Atlas project is a consumer repository with an `atlas.project.yaml` at its
root. Commit the descriptor and sources in the consumer repository. Keep the
Atlas engine checkout in a pinned submodule and commit its gitlink in the same
superproject. The gitlink records the engine revision. The descriptor's
`engine` field describes its location.

```yaml
version: 1
engine: vendor/atlas
content:
  textures: sources/images
  ui_scripts: content/scripts/ui
paths:
  cache: .atlas/cache
  package: dist
```

## Create a project

In the Atlas editor, choose **Project → New Project**, enter the project name and location, then confirm the displayed destination with **Create Project**. The editor opens the resulting project in a new window. The scaffold stages its Git files locally and pins the engine version that introduced the version 1 project contract. See the [File and Project ribbons](editor.md#file-and-project-ribbons) for opening and saving projects.

## Launch

Select the descriptor explicitly with `atlas_editor --project path/to/atlas.project.yaml`
or `atlas_game --project path/to/atlas.project.yaml`. An omitted `--project`
uses the existing standalone behavior. Use an absolute descriptor path to launch
from any working directory. Relative paths inside the file resolve against
the descriptor's parent, including after relocation. The editor resolves
relative `--document` and `--flow` arguments from that parent in project mode.
`--asset-root` is available for standalone editing.

The editor creates missing project source directories and an empty catalog on
first launch after scope validation. The runtime loads an existing catalog and
prepares its read-only mount before creating a window. The current runtime
still displays its built-in sample. The engine ships that content and its
built-in editor tools separately from consumer sources.

## Version 1 schema

`version: 1` is required. All other fields have defaults. The descriptor
accepts one YAML document. Unknown and duplicate keys, nonportable paths, and
case-insensitive directory overlaps fail validation.

| `content` field | Default directory | Persistent catalog root key |
| --- | --- | --- |
| `ui` | `content/ui` | `ui` |
| `view_models` | `content/view_models` | `view_model` |
| `flows` | `content/flows` | `flow` |
| `ui_scripts` | `content/scripts/ui` | `script` |
| `application_scripts` | `content/scripts/application` | `application_script` |
| `textures` | `content/textures` | `texture` |
| `shaders` | `content/shaders` | `shader` |
| `materials` | `content/materials` | `material` |
| `video` | `content/video` | `video` |
| `audio` | `content/audio` | `audio` |
| `localization` | `content/localization` | `localization` |
| `menus`, `submenus`, `popups`, `widgets`, `palettes` | Matching plural under `content/` | Matching singular |

UI and application scripts share the catalog's `script` asset type. The
two keys keep the physical directories and their ownership distinct. The
catalog at `atlas.catalog.xml` stores the stable project namespace, asset IDs,
type, logical root, relative filename, and exact byte length. Content
acquisition, including Lua, uses that catalog and the streamer. The editor owns
atomic authoring writes and catalog publication. Moving a root in the descriptor
requires moving its assets together; project preflight rejects a catalog whose
sources are missing or no longer match its metadata.

| Area | Default | Ownership |
| --- | --- | --- |
| `engine` | `vendor/atlas` | Pinned Atlas submodule, including engine fixtures |
| `paths.add_ons` | `addons` | Reserved for add-on sources and independent catalogs |
| `paths.tests` | `tests` | Consumer test sources and fixtures |
| `paths.cache` | `.atlas/cache` | Derived data |
| `paths.generated` | `.atlas/generated` | Generated sources and tooling products |
| `paths.build` | `build` | Build outputs |
| `paths.package` | `dist` | Package outputs |

Use slash-separated relative paths with letters, digits, underscores, periods,
and hyphens. Dot segments, drive paths, device names, alternate data stream
syntax, and links or junctions that alias these surfaces are rejected. Project
assets can use subdirectories inside their declared root. The editor authorizes
document paths, flow drafts, and their recovery files against their source roots.
Runtime launch never provisions directories or publishes catalogs.

Engine, project, and add-on storage are independent. The project catalog binds
only its own typed content. Add-on discovery and mount composition remain
separate tooling work. Any future composition must reject a duplicate catalog
namespace; equal names in separate namespaces do not alias asset IDs.

## Source control

Create a consumer repository with `git submodule add <atlas-repository> vendor/atlas`,
check out the chosen engine revision within the submodule, and commit the engine
gitlink. Build outside the submodule with a project-owned output directory.
Commit authored sources, tests, `atlas.project.yaml`, and `atlas.catalog.xml`.
A consumer using the defaults can ignore these generated paths.

```gitignore
/.atlas/
/build/
/dist/
*.atlas-recovery.xml
*.atlas-flow-recovery.xml
```

Update the ignore patterns if you override output paths. The project scaffold
generator and VS Code workspace setup use this contract. See the
[workspace design](editor_ux_workspace_study.md).

## Build and run a new project

**Project → New Project** generates a consumer-owned CMake project and
`src/main.cpp`. The entry point selects the starter UI by its persistent ID.
The runtime acquires `content/ui/startup.xml` through the catalog and the
streamer. Save edits through Atlas Editor so the catalog and source revision
stay in sync.

From the new project's root, initialize the engine gitlink and its pinned
dependencies. The generated preset uses the Visual Studio 2022 ClangCL
toolset for Windows x64.

The scaffold compiles `src/main.cpp` and Atlas host sources together in
`atlas_project`. When using an engine revision with the
[RTTI policy](windows_development.md#runtime-type-information), private
`/GR-` applies to the whole executable. The current scaffold pins an earlier
revision. Separately compiled client targets choose their own RTTI mode.

```powershell
git submodule update --init
python -m pip install -r ./vendor/atlas/scripts/ci/requirements.txt
& ./vendor/atlas/scripts/bootstrap_dependencies.ps1
cmake --preset windows
cmake --build --preset debug
ctest --preset debug
./build/bin/Debug/atlas_project.exe
```

The smoke test presents the starter screen with WARP and exits. For a launch
from outside the project root, pass `--project` with the descriptor path.
The generated development launcher mounts loose project sources. Use the
editor's packaging workflow to distribute a standalone build.

## Package a Windows game

Open **Project → Project Settings** in the Ribbon. Enter the game name, version
and output parent folder. Choose a build profile and the matching runtime kit.
Leave the icon field empty to use the Atlas icon, or select a Windows ICO.
**Save** keeps these choices in `project_package.yaml` next to `atlas.project.yaml`
in the project root. Project Settings reloads it on every open. This sidecar can hold
machine-specific paths, so keep it local if collaborators use different locations.

**Startup Flow** defaults to the graph open in Flow Manager. It can also select
a runtime Flow asset from the project catalog. The graph's initial nodes and
screen bindings determine what opens. Complete those bindings before packaging.
Callable conditions authored for editor preview require a runtime callable
registry and are rejected when exporting the current graph.

Under **Project → Build Tools** in the Ribbon, choose **Cook Project** to save
the current sources and prepare the startup Flow, its dependencies, and the
project palette. The editor reports the cooked directory under the project's
cache path (`.atlas/cache/cooks` by default). **Incremental Cook** starts
enabled and reuses the most recent compatible cook. Turn it off to prepare
every selected asset again. Both modes leave a generation that a later cook can
reuse. The cache retains published generations and can be cleared with the
editor closed.

Choose **Package Project** in the same Ribbon group to save the current sources,
prepare the current content using the **Incremental Cook** setting, and publish
`<name>-<version>-<profile>` in the output folder.
The folder includes the renamed executable, runtime DLLs, licenses, and the
Zstandard bundle. An existing folder is preserved. Move the entire folder
together and open the executable directly. This workflow uses the Atlas game
host from the selected runtime kit. The consumer project's generated C++
launcher remains a development entry point.

### Runtime kits

Create a kit from a Windows x64 engine build that includes the `game` component.
Configure a separate build directory for each profile. Build `atlas_game`, then
install the `game_runtime` component to an empty folder and select that folder
in Project Settings.

| Profile | CMake configuration | Configure options |
| --- | --- | --- |
| Debug | `Debug` | `-DATLAS_SHIPPING_BUILD=OFF -DATLAS_PROFILING=auto` |
| Test | `Release` | `-DATLAS_SHIPPING_BUILD=OFF -DATLAS_PROFILING=on` |
| Shipping | `Release` | `-DATLAS_SHIPPING_BUILD=ON -DATLAS_PROFILING=off` |

```powershell
cmake --preset windows-clang -B build/game-shipping -DATLAS_COMPONENTS=game -DATLAS_SHIPPING_BUILD=ON -DATLAS_PROFILING=off
cmake --build build/game-shipping --config Release --target atlas_game
cmake --install build/game-shipping --config Release --component game_runtime --prefix build/runtime-shipping
```

Debug uses the developer CRT. Test runs optimized code with runtime diagnostics
and supports `--profile-output <trace.json>` to capture a Chrome trace.
Shipping uses the optimized protected executable with profiling compiled out
and runtime diagnostic sinks disabled. Kits exclude sanitizer and coverage builds.

## Bundle encryption settings

Open **Project → Project Settings → Bundle Encryption** in the Windows editor to select a bundle
encryption suite and the default key version. Leave asset type overrides
empty to use one key for the project. Set an override such as `audio=2` to
use a separate credential for that type. The editor stores the public
policy in `bundle-encryption.yaml` alongside the descriptor and saves key
material through Windows Credential Manager. See
[bundle encryption](asset_bundle_encryption.md) for key provisioning. An encrypted
distribution requires provisioning the corresponding credentials for its running
user on the target computer. The export contains public policy and encrypted
payloads; credentials stay in the configured key provider.
