# Asset bundles

Link `atlas::asset_bundles` and include
[`writer.hpp`](include/atlas/asset_bundles/writer.hpp) in offline build tools.
Pass one compiled catalog, distinct typed roots and exactly one stable borrowed
payload per reachable ID. Include every dependency and named product. Assign
each shared ID one context. The writer orders contexts bytewise, then IDs.
An empty context for all inputs gives size-only placement.

Use `options::codec = compression::zstd` to let the writer try Zstandard
level 3 per chunk. It keeps a frame if encoding it saves at least 5% and
16 stored bytes. Audio and video assets use plain chunks. The default is
the plain 1.0 profile. See the [measurements](../../docs/asset_bundle_compression.md).

Original bytes must match the catalog extent. The caller owns acquisition
and binds the source revision to its bytes. For prepared UI, Flow, ViewModel
and palette inputs the corresponding decoder checks the complete envelope.
UI and Flow identities and embedded revisions must resolve through required
catalog edges. Flow screens require matching prepared views. Materials can
be embedded in views. Keep media in binary members.

`write` returns an owned, fully validated package. Keep the previous value
until the call succeeds. `validate` compares a candidate against canonical
bytes derived from the same snapshot, inputs and options. It never allocates
or computes ranges from candidate fields. Both calls are synchronous and
perform no filesystem operations. Disk publication belongs to the packaging
tool, which should stage a fresh generation and switch the active reference
only after successful verification. Never overwrite a live generation in place.

## Limits and invalidation

This in-memory writer admits up to 256 MiB of member bytes including headers
and padding, 4,096 members, 65,536 chunks, 1 MiB per logical chunk and 64 bytes
per context key. The catalog bounds metadata and links. A chunk that cannot
fit in an empty member fails the build. Caller buffers, manifest, plan and
codec working memory are additional. These limits apply to the build tool.

Rebuild the complete generation when roots, reachable links, typed identities,
revisions, importer/settings versions, representations, payload bytes, contexts,
placement options or wire profile change. Reprepare affected dependents first.
A source relocation alone preserves output. No cache is persisted. Compare
complete bytes for reuse because the package ID is a non-cryptographic check.

See the [wire specification](../../docs/asset_bundle_wire.md) and
[compatibility vectors](../../docs/asset_bundle_fixtures.md).
