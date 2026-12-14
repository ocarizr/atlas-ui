# Versioned asset bundles

This is the design contract for [#82](https://github.com/ocarizr/atlas-ui/issues/82).
The [offline writer](../libs/asset_bundles/README.md) implements the
[plain 1.0 and compressed 1.1 wire formats](asset_bundle_wire.md). The runtime
streamer reads both profiles. The [compatibility fixtures](asset_bundle_fixtures.md)
cover the original plain format.

## One package, one index

A package has **one manifest** and **one or more binary bundle files**. The
manifest is the entire read-only catalog for one project snapshot. Each bundle
is a header followed by aligned blocks of stored bytes. No bundle carries a
second asset index. A lookup needs neither a directory scan nor a search through
bundle headers.

```text
typed asset ID + logical range
  -> manifest entry + intersecting chunks
  -> (bundle ID, file offset, stored length) for each chunk
  -> streamer reads, verifies and decodes
  -> exact requested bytes in logical order
```

The composition root selects the manifest and authorized package directory
through configuration. Only mounting infrastructure sees relative bundle names.
Moving the directory as a unit preserves every reference. The package contains
no editor workspace state, source locators, allocation watermark, pointers,
residency keys or mount generations. The [source catalog](assets.md#xml-catalog-v1)
remains authoritative for authoring. CPack distributes executables independently.

## Identification and compatibility

The binary manifest and bundle headers have distinct fixed magic values. Each declares
its format major and minor version, header length, total file length, required
features, project namespace and package ID. A bundle also declares its bundle
ID. The package ID binds one build's files together and is reproducible for
identical baseline inputs and options. Bundle IDs are unique within the package.
Neither identifier participates in asset identity.

Use little-endian integers and unsigned 64-bit byte offsets and lengths.
Namespace bytes retain their canonical catalog order. Encode ordinals as
numbers. Never serialize native structures, enum ordinals or ABI padding.
The wire specification must assign magic bytes, field widths and positions,
record framing, alignment constants and transform identifiers before producing
binary fixtures. This design does not assign those values or select algorithms.

- V1 starts at 1.0. Manifest and member files must agree on version, project
  and package identity. Reject unknown majors, unsupported required features
  or records, nonzero reserved fields and unsupported transform IDs or versions.
- A newer minor version may add explicitly optional, length-delimited metadata.
  Skip it only after checking its bounds and integrity. A change to lookup,
  byte interpretation, verification or resource accounting cannot be optional.
  Incompatible changes require a new major version and repackaging.
- The catalog type vocabulary, prepared payload schemas and transform versions
  evolve independently. Reject unknown types and unsupported required payload
  versions. Never reinterpret an unknown format as loose content.

## Manifest records

The manifest declares counts and bounded extents for its tables. Tables must
be disjoint and account for the entire body, including specified padding and
extensions. All references below resolve within this manifest.

| Record | Required information |
| --- | --- |
| Package | Header, alignment, table directory, integrity profile and manifest check |
| Bundle | Bundle ID, relative name, exact file and header lengths, header check |
| Asset | Persistent ID, exact type, authored revision, importer and importer/settings versions, representation and schema version, logical byte length, links and ordered chunk span |
| Link | Owner, target ID, expected type and revision, dependency or named derived role |
| Chunk | Owner and ordinal, logical offset and length, bundle ID, physical offset and stored length, transform descriptor and integrity check |

Use the [persistent ID](assets.md#persistent-identity) from
[#127](https://github.com/ocarizr/atlas-ui/issues/127) and exact catalog type
name from one validated snapshot. Preserve IDs across cooking, moves, repacking
and changes to chunk boundaries. Preserve revisions and importer provenance
through packing. An optional source fingerprint describes the authored input
only. The logical length measures the bytes supplied to the consumer after
storage decoding. For example, a [prepared UI record](ui_authoring.md#prepared-ui-and-materials)
can differ in length from its XML source while retaining the same ID and revision.

Include the selected roots and their complete typed dependency and retained
product closure. Check prepared references against that snapshot. Reject missing,
foreign, duplicate or unallocated IDs at build time. At mount, enforce a single
nonzero namespace, valid ordinals, unique IDs, positive revisions and versions,
exact target types and revisions, unique dependency targets and unique product
roles per owner. Required edges form a directed acyclic graph. A derived link
cannot target its owner, but a product may depend on its source. A deleted ID
must fail lookup.

Order the asset index by ID, dependencies by target ID, products by role,
bundles by bundle ID and each asset's chunks by logical offset. Every chunk
belongs to exactly one asset. The index supports direct ID lookup followed by
binary search for the first intersecting chunk. Empty assets have no chunks.

## Placement and byte ranges

Packaging can group assets by context and roll over to a new file at a configured
physical byte ceiling. Context assignment, shared dependency placement and the
ceiling are writer inputs. A shared asset gets one entry even if several contexts
use it. A single context supports size-only packing. The reader never infers
placement from context, file name or order.

For deterministic baseline output, use stable context and ID order, explicit
tie breaking and reproducible chunk boundaries. Account for the header, padding
and actual encoded bytes before appending a chunk. An exact fit is valid.
On overflow, start a new file before the chunk. An asset may span files.
Each chunk must fit entirely in one. If even an empty file cannot hold the chunk,
reduce the chunk size deterministically or reject the profile before publication.
Do not depend on worker completion order, timestamps or absolute build paths.

- All ranges are half-open. Logical offsets start at byte zero of the decoded
  asset. Nonempty chunks partition its logical range exactly, without gaps,
  overlaps or zero lengths. Chunk ordinals are contiguous starting at zero.
- Physical offsets start at byte zero of the named file, including its header.
  Align each start after the header or previous stored extent to the declared
  supported power of two. Padding is zero and excluded from both lengths.
  Reject overlapping or aliased extents, unaccounted gaps and trailing data.
  The final extent ends at the declared file length. A header-only member is
  valid for a package with no payload bytes.
- Check `offset <= extent` and `length <= extent - offset` before computing an
  end. Check counts, products, alignment rounding, sums and conversions to
  host and backend sizes before allocation or I/O. Reject overflow, truncation
  and short reads. A storage offset is never a process memory address.

## Storage representation

The baseline is uncompressed and unencrypted. **Every unencrypted chunk must
use a reversible storage encoding** so opening a bundle in a text editor does
not directly expose localization strings, XML or scripts. Raw passthrough is
invalid even when encryption is disabled. Encode each chunk independently.
The manifest stores metadata only, without previews or inline source text.
Encoding offers no confidentiality or authentication. Anyone with the decoder
can recover the original bytes. The [worked example](asset_bundle_fixtures.md)
uses Base64 to illustrate the storage overhead and range translation.

Each descriptor states the ordered stages, their IDs and versions, exact input
and output lengths and bounded parameters. Adjacent lengths must agree. The
first input is the logical chunk and the last output is its stored extent.
Absence of compression or encryption is explicit. No implicit defaults or
fallbacks are allowed.

| Write order | Contract |
| --- | --- |
| Optional compression | Independent chunk, codec ID and version, uncompressed and compressed lengths. No dependence on preceding chunks. |
| Storage encoding or authenticated encryption | Encoding ID and version for unencrypted data. Encryption instead requires suite ID and version, external key ID and version, nonce and authentication tag per chunk. |
| Integrity | Versioned check over stored bytes per chunk. The manifest covers those checks, all metadata, member header checks and padding rules. Exclude the manifest check field from its own input. |

Verify the manifest and member headers before trusting routes. The writer
validates all payloads and padding before publishing a package. The native runtime
mount validates metadata and file extents without a full payload scan. Each read
verifies the entire intersecting chunk and its preceding padding, including for
a one-byte read. Corruption
in an untouched payload can therefore surface on first access. Baseline checks
detect accidental damage. They cannot establish who produced a package.

For [#130](https://github.com/ocarizr/atlas-ui/issues/130), the manifest needs
its own versioned suite, key reference, nonce and authentication tag. Authenticate
the full manifest excluding its tag, including bootstrap fields, feature
requirements and key IDs. Define the threat model and exposed metadata before
selecting a suite or provider.
Treat the bounded bootstrap as untrusted until verified against host policy.
Bind each authenticated chunk to the package, asset ID, type, revision, ordinal,
both ranges, bundle ID and transform parameters. Require unique nonces per key,
including across builds and the manifest. Keys come from external provisioning.
Never log keys or payload bytes. Reject missing keys, failed authentication
and downgrade attempts. Authenticate before releasing decrypted data to
[#129](https://github.com/ocarizr/atlas-ui/issues/129) decompression or use.
Compare verified logical results across encrypted builds without requiring
identical ciphertext. Neither optional capability is required for the baseline.

## Mount and read transactions

1. Acquire bounded manifest bytes through streaming. Validate framing, version,
   integrity, counts, graph, transforms and ranges in private candidate state.
   Enforce [portable relative paths](assets.md#xml-catalog-v1) and canonical
   containment under the authorized root. Reject duplicate names under ASCII
   case folding, file aliases, escapes and missing or non-regular members.
2. Capture each member's file generation, check its actual length and header
   against the manifest and validate the complete route table. Reject duplicate
   bundle IDs and any second mount claiming an active project namespace.
   Only an explicit replacement may supersede a mount. Publish one immutable
   snapshot with a fresh generation after every check succeeds. On failure
   discard the candidate and keep the prior resolver intact. Never merge by
   load order or fall back to loose files.
3. Resolve the typed ID and optional expected revision. Check the exact logical
   range. Zero bytes anywhere through EOF succeed without payload I/O. For a
   nonempty request, read only intersecting chunks, verify them, reverse the
   storage stages and check decoded lengths. Copy intersections in logical order
   into one private result. No prefix escapes if a later chunk fails.
4. Follow [source generation and ownership rules](streaming.md#source-generations).
   A changed file fails the read. Check the stamp against the current mount
   before publication. Old owners retain valid snapshots and completed buffers.
   On failure, cancellation or shutdown, retire native operations and ready
   jobs before releasing their buffers and quotas. Report bounded diagnostics
   with stage, reason and known asset, bundle and chunk identifiers.

The [typed streamer](../libs/streaming/include/atlas/streaming/catalog_streamer.hpp)
uses contiguous routes for raw sources and chunked routes for packages.
Consumers keep their existing logical requests. Ready CPU jobs verify the
encoded bytes and decode directly into the requested intersection. Each job
queues the next intersecting chunk or delivers the assembled result.

## Resource limits

V1 retains the catalog limits of 4,096 assets, 64 links per asset and 16,384
links total. Limit member files to the existing 4,096 backing sources per mount.
Before accepting untrusted input, the host must also set finite maxima for

- manifest bytes, parsed metadata, table and chunk counts, names, parameters
  and diagnostic bytes, including simultaneous candidate and active snapshots
- stored, intermediate and decoded bytes per chunk, expansion ratio, concurrent
  chunks and total temporary bytes across active requests
- logical bytes per request, pending operations and retained output bytes,
  including results still owned by consumers.

Package declarations cannot raise host limits. Validate declared costs before
allocation and enforce actual output bounds during decoding. Reject a chunk
that cannot fit by itself. Process larger spans in bounded batches. Charge
temporary storage separately from the [streamer output budget](streaming.md#read-contract).
Reject over-budget requests before dispatch. These limits do not require the
whole asset or package to fit in memory.

The reader accepts at most 8 MiB of manifest bytes, 65,536 chunks and
1 MiB of decoded data per chunk. The host can lower the manifest ceiling and
set the total temporary-byte budget (8 MiB by default). Each accepted nonempty
read reserves the largest combined temporary extent of any intersecting chunk.
The extent includes alignment padding and stored bytes, plus the intermediate
frame, decoded bytes and decoder context allowance for compressed chunks. A
logical read holds one stored transfer and processes one chunk at a time. Native
file slots, pending logical requests and retained output bytes keep their own
streamer limits.
