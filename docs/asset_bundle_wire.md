# Plain bundle 1.0

All fields are unsigned little-endian u64 unless marked u32 or u16. Strings
are u32 byte count then ASCII bytes. Records concatenate without padding.
The common 64-byte header contains four literal bytes ATBM (manifest) or
ATBB (member), u16 major 1, u16 minor 0, header size, file size, required
flags (zero), 16 namespace bytes, package ID and a final word. This word is
the one-based member ID or the manifest profile (u32 alignment 16, u16 check
ID 1, u16 check version 1). All checks use FNV-1a-64 for accidental damage.
Package ID hashes the namespace followed by the asset, link and chunk tables.

The 168-byte manifest header continues with four triples (count, absolute
start, byte length) in table order, then the check over the entire manifest
except bytes [160,168). Tables follow immediately in this order.

- Member stores ID, file size, header size, header check and name
  (`bundle_<decimal ID>.bin` without leading zeros).
- Asset stores local ordinal, revision, type string, importer string, u32
  importer version, u32 settings version, u32 representation (1 original,
  2 prepared by type), u32 schema (1 original or inner envelope version),
  logical size, then u32 first link, count, first chunk and count.
  Indices start at zero, including insertion positions for empty spans.
- Link stores owner ordinal, target ordinal, target revision, type string
  and role string (empty for a required dependency).
- Chunk stores owner ordinal, chunk ordinal, logical offset, logical size,
  member ID, file offset, stored size and stored check. Four u32 pairs
  (ID, version) specify compression (0,0), encoding (1,1 for padded standard
  Base64), encryption (0,0) and parameter byte count plus reserved zero
  (0,0). No intermediate buffer changes size outside encoding. Additional
  stages require a new required feature with explicit intermediate lengths
  and bounded parameters. Reject unsupported profiles. Encryption must use
  fresh nonces and authenticated metadata as specified by the design.

Members contain zero alignment padding and independent encoded chunks.
The [design](asset_bundles.md) defines ordering and range invariants.

The runtime accepts schema 1 for original payloads. Prepared payloads use UI
schemas 2 through 15, Flow schemas 1 and 2, and ViewModel and palette schema 1.
Type-specific loaders still validate each prepared payload's envelope and content.
