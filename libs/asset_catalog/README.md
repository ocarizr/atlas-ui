# Asset catalog

`atlas::asset_catalog` owns persistent typed IDs, canonical XML v1 metadata,
and validated read-only snapshots. Catalog parsing consumes caller-owned bytes.
The streamer owns acquisition and the editor owns authoring persistence.

Use the `try_` APIs for identity parsing, formatting, allocation, compilation,
resolution and XML. Check `error_if()` before borrowing a value. A
`catalog_error` retains its category and owns its diagnostic after the input
has gone away. Rejected allocations leave the watermark unchanged. Missing
references and type conflicts are separate outcomes. Compilation and XML
parsing publish complete immutable snapshots only.

Use direct forms only for trusted inputs. Refused identities and lookups
have a zero ordinal or revision. Serialization returns an empty string on failure.
Failed compilation and parsing produce a catalog whose `valid()` returns false.
A rejected catalog cannot be mounted. Use `try_parse_type` for type tags. Global allocator exhaustion is outside the checked
metadata validation contract.

See the [asset and mount contract](../../docs/assets.md).
