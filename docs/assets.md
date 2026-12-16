# Assets and storage

## Current content

The repository maps loose assets through `assets/manifest.xml`. The CI validator
parses XML, validates asset identities/paths and resolves declared references.
Shader and image inputs are staged for the native application demonstration.
See [asset validation](ci_and_delivery.md#assets-and-delivery) for the inventory
contract. XML is serialized application content; YAML is configuration.
[UI authoring](ui_authoring.md)
uses typed catalog references for model definitions, Lua and textures.
[ViewModel XML and native factories](mvvm.md) are implemented independently of
asset acquisition and editor persistence.

## Asset-management boundary

`atlas::asset_catalog` provides a shared persistent identity and a validated
read-only snapshot for project authoring, cooking and runtime mounting. The
editor asset browser and persistence commands have their own ownership. The CI
inventory, low-level streamer keys, temporary image residency keys and GPU
handles remain separate contracts.

| Context | Reference and resolution |
| --- | --- |
| UI documents and other content | Typed persistent asset ID, without physical paths |
| Development/editor | Shared catalog maps IDs to authorized loose sources and derived products |
| Packaged application | Prepared mount routes map the same IDs to logical ranges in registered backing sources |
| Consumer resource ownership | Temporary CPU/GPU handles with their own generations and lifetimes |

### Persistent identity

An ID is 32 lowercase hexadecimal digits for a nonzero 128-bit project
namespace, a colon, and 16 lowercase hexadecimal digits for a positive 64-bit
ordinal. Type is a separate field in every serialized reference. A composition
root provisions the namespace once and commits it with the central catalog. Use
a fresh namespace for an independent project. A checkout or relocation of the
same project preserves it. Ordinal zero is reserved, and the maximum ordinal is
the exhausted allocation watermark.

The project catalog owns one monotonic allocation watermark, `next-local`.
Allocation reserves the next ordinal and advances the watermark. Persist the
watermark even after deletion or abandoned allocations. A rename, move or
relink updates only the locator when the bytes and importer settings are
unchanged. Changes to bytes or import settings advance `revision`. A copy or an
import from another project receives a fresh local ID. Import tools must remap
references explicitly into the local namespace. V1 rejects cross-namespace
edges, duplicated IDs and case-insensitive duplicate source locators. Concurrent
authoring branches that allocate the same ordinal need an explicit ID and
reference remap before their catalog changes can be combined.

### UI presentation kinds

The original ten asset tags keep their numeric values. `menu`, `submenu`,
`popup` and `widget` are appended UI-family kinds recognized by `assets::is_ui`.
Each has its own exact typed reference and source-root category in the editor.
They share the UI document implementation; video and other media are not UI
asset kinds. Legacy `ui` remains valid and is not silently reclassified.
Older readers reject unknown new kind names; new readers retain legacy input.
Typed UI source metadata must match its catalog kind before import/load can
publish. Updating a display name/path preserves the reference; intentionally
converting its kind requires updating affected typed references together.

### XML catalog v1

The central document is the authoritative source metadata. It owns type,
locator, logical byte length, revision, importer and importer/settings versions,
typed dependencies and named derived links. An optional `source-hash` attribute
stores a lowercase 64-digit SHA-256 fingerprint. Older records without a
fingerprint remain readable. The editor populates it on import or refresh. The catalog is independent of the
editor and accepts bytes acquired by the composition root. The editor can edit
a draft and compile a complete replacement before saving or publishing it.

```xml
<asset-catalog version="1" namespace="018d0b95cf2673c6a0d7dd8ce5d29b23" next-local="3">
  <asset id="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"
         type="ui" root="ui" path="menus/hud.xml" revision="1" byte-size="128"
         importer="raw" importer-version="1" settings-version="1">
    <dependency id="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002" type="view_model"/>
  </asset>
  <asset id="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"
         type="view_model" root="view_models" path="hud.xml" revision="1" byte-size="96"
         importer="raw" importer-version="1" settings-version="1"/>
</asset-catalog>
```

A derived link uses `<derived role="preview" id="…" type="texture"/>`.
Required dependency edges must form a directed acyclic graph. Derived links
identify products and may point to a product that depends on its source.
Missing or type-invalid references invalidate the candidate, as do repeated
dependency edges or product roles. Serialization orders assets by ID,
dependencies by ID, and products by role. V1 accepts up to 4,096 records, 64
links per record, 16,384 links per catalog, 512 bytes per source path and 8 MiB
of XML. Metadata fields use literal values without XML entity or character
references. Names and path components use ASCII letters, digits, underscores,
periods and hyphens. Root and role keys are case-sensitive. Paths use forward
slashes, reject dot segments, reserved Windows device names and trailing dots,
and are checked for case-insensitive collisions within a root.

### Mount and migration

Project YAML configuration supplies authorized root keys and directories to the
composition root. The resolver consumes that typed root mapping. Loose mounting
checks canonical containment, regular-file status and the declared length
before starting the streamer. The application controls the roots. Typed reads
check [source generations](streaming.md#source-generations) to detect file
replacement. Runtime asset references contain only ID and type, and asset
consumers receive metadata and bytes through typed reads.

A prepared mount can route an ID and revision to a raw range of a registered
memory or file source. The [bundle backend](asset_bundles.md#storage-representation)
resolves the same typed requests through a validated manifest of encoded chunks.
Each completion carries the mount generation and asset
revision. At the publication boundary the owner checks `accepts(stamp)` on the
current mount, then applies its frame/activation rules. Replacing a mount
invalidates completions even when ID and content revision are unchanged.

To migrate a legacy inventory, provision a project namespace, allocate one ID
per retained entry, fill typed metadata and rewrite references using an explicit
old-key-to-ID mapping. Prepared routes can bind those IDs to existing streamer
keys during migration. The `assets/manifest.xml` CI inventory and existing
string-keyed reads retain their current format and behavior.

The editor owns asset-management commands such as import, move, rename, relink,
reference inspection and deletion. The reusable catalog/resolver owns identity,
type/reference validation and consistent lookup. Catalog/bootstrap reads retain
the streamer boundary. Source/catalog editing requires an explicit persistence
service; the current streamer exposes reads only.

Shared identity is tracked in [#127](https://github.com/ocarizr/atlas-ui/issues/127),
editor asset management in [#128](https://github.com/ocarizr/atlas-ui/issues/128),
and external project setup in [#105](https://github.com/ocarizr/atlas-ui/issues/105).

## Runtime boundary

The streamer is the sole application-managed storage read boundary. Composition
roots register memory bytes or authorized loose paths in a catalog. Consumers
request logical asset IDs and exact ranges, then receive immutable owned bytes or
errors. Codecs and graphics consumers do not open files independently. Build tools
and isolated fixture setup are outside the running-application boundary.

The acquisition path is:

```text
typed catalog mount -> registered memory / authorized loose files
    -> bounded streamer request
    -> ready CPU completion/preparation job
    -> consumer resource ownership
    -> fenced GPU upload where required
```

Disk reads use bounded Windows IOCP, with operation-specific cancellation and
completion acknowledgment before reclamation. Streaming may span frames. Consumers
poll readiness or schedule ready continuations, keep placeholder presentation, and
publish usable results at controlled boundaries. CPU workers do not wait for I/O.
See [streaming](streaming.md) and
[renderer content](renderer_content.md).

## Packaging boundary

The main workflow uses CPack to assemble executable deliverables, runtime dependencies,
documentation and notices. PR workflows validate without packaging/publishing.

```powershell
atlas_cook --project atlas.project.yaml --root ui 018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001 --output cooked_v1
atlas_package --input cooked_v1 --output package_v1 --profile plain
```

Pass `--root <type> <id>` once for each selected root. The cooker reads the
project's catalog and captures the required dependency and named-product
closure through the streamer. It encodes UI, Flow, ViewModel and palette
records with their prepared codecs and copies other payloads as original
bytes. The intermediate directory contains `catalog_v1.xml` and one file per
retained ordinal. Asset IDs, authored revisions, links and importer versions
carry through both commands. The package contains `manifest.atlas` and its
relocatable member files.

Create the output parent directory before running either command. The tools
validate all selected content before publishing through a sibling-directory
rename. An existing output is accepted only if its entire file set and bytes
match. Use a fresh directory when a dependency, importer, or payload change
produces a new generation. Identical inputs produce identical unencrypted
packages with the same profile after relocating the authored or cooked
directory. Each tool admits at most 192 MiB of logical payloads, and the writer
applies its own file and encoded size limits.

Start an incremental cook by adding `--incremental` to the first invocation.
For a later cook, pass `--previous cooked_v1 --output cooked_v2` with the same
project and the desired roots. The cooker captures the selected sources again
and skips preparation for each verified hit. Reuse keys include source bytes,
authored revisions, importer and settings versions, transitive required
dependencies, and the cooker build. Each named product has its own reuse key.
An absent, incompatible, or damaged cache entry is rebuilt. Use a previous
generation from a trusted local cook. Its optional `cook_index_v1.txt` is
published with the intermediate outputs and stays out of runtime packages.
The command reports the number of reused assets on success.

Select `--profile plain` for uncompressed chunks or `--profile zstd` to allow
lossless chunk compression. Audio and video assets retain their source codecs.
Add `--encrypt-project atlas.project.yaml` to either profile to use the
matching project's encryption policy and externally supplied keys. Encrypted
builds use fresh salts and are compared by their decoded content. Exit status 2
indicates invalid arguments or an unsupported profile. Exit status 1 indicates
an input, validation or publication failure.
See [bundle encryption settings and external keys](projects.md#bundle-encryption-settings).

The [asset bundle design](asset_bundles.md) defines one read-only manifest
per package. It maps the same persistent typed IDs to logical chunks in one
or more binary files. The [compatibility fixtures](asset_bundle_fixtures.md)
show context grouping, file rollover and an exact read spanning two files.
Unencrypted payloads require reversible encoding. The [offline writer](../libs/asset_bundles/README.md)
produces and validates [plain and compressed packages](asset_bundle_wire.md) in memory.

Launch the runtime with `--bundle <manifest>` to use a package. Keep the
manifest and member files together when relocating the package. A standalone
project executable uses its built-in startup UI ID. The generic game executable
takes `--startup-ui <asset ID>`. The startup asset can contain authored XML or a
supported prepared view. Development launches select the loose project with
`--project <atlas.project.yaml>`.
