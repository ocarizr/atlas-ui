# Asset bundle compatibility fixtures

These are logical test vectors for the [v1 design](asset_bundles.md). They
specify the input, mapping and expected reads independently of a production
serializer. Header sizes, names, alignment and Base64 below are illustrative.
They do not assign bytes or algorithm IDs to the wire format.

## One manifest and three files

Use project namespace `018d0b95cf2673c6a0d7dd8ce5d29b23` and source watermark
`4`. Append a colon and the 16-digit lowercase hexadecimal ordinal to obtain
each persistent ID. All three records use importer `raw`, importer and settings
versions 1 and the original bytes as their logical representation. The data
is synthetic storage input. No language parser runs in this fixture.

| Ordinal | Type | Revision | Context | Logical bytes | Required target |
| --- | --- | ---: | --- | --- | --- |
| 1 | `localization` | 7 | `locale` | `Play\nSettings\nQuit\n` | None |
| 2 | `script` | 3 | `menu` | `return 7` | 1, `localization`, revision 7 |
| 3 | `texture` | 1 | `menu` | Empty | None |

Each `\n` denotes one LF byte. Use eight logical bytes per chunk except at
the end of an asset. For this example, each file has a 32-byte header, a
16-byte alignment and a 64-byte ceiling. Encode each chunk separately with
padded Base64, without line breaks. The single manifest lists all three files
and these four chunk records. Offsets and lengths are decimal bytes.

| Asset | Chunk | Logical offset | Length | Bundle | File offset | Stored length | Stored bytes |
| ---: | ---: | ---: | ---: | --- | ---: | ---: | --- |
| 1 | 0 | 0 | 8 | `locale_0` | 32 | 12 | `UGxheQpTZXQ=` |
| 1 | 1 | 8 | 8 | `locale_0` | 48 | 12 | `dGluZ3MKUXU=` |
| 1 | 2 | 16 | 3 | `locale_1` | 32 | 4 | `aXQK` |
| 2 | 0 | 0 | 8 | `menu_0` | 32 | 12 | `cmV0dXJuIDc=` |

The first file has four zero padding bytes at offsets 44 through 47. Its next
aligned start would be 64, leaving no room for four more bytes. Roll over
before writing the final chunk. The context change starts another file.
The expected file lengths are 60, 36 and 44 bytes respectively. Asset 3 owns
no physical bytes. The manifest must still resolve it.

## Exact reads

Read asset 1 with type `localization` and expected revision 7. Each row starts
with a cold payload cache. Read and verify the entire stored extent for each
listed chunk. No read needs the script or an unrelated localization chunk.

| Logical offset | Count | Chunk ordinals | Result |
| ---: | ---: | --- | --- |
| 0 | 19 | 0, 1, 2 | `Play\nSettings\nQuit\n` |
| 5 | 3 | 0 | `Set` |
| 7 | 2 | 0, 1 | `tt` |
| 8 | 1 | 1 | `t` |
| 14 | 5 | 1, 2 | `Quit\n` |
| 18 | 1 | 2 | `\n` |
| 19 | 0 | None | Empty |
| 19 | 1 | None | Range error |
| 20 | 0 | None | Range error |

For `(14, 5)`, acquire 12 bytes at offset 48 in `locale_0` and four at offset
32 in `locale_1`. Take the last two decoded bytes of chunk 1 and all three
of chunk 2. Reversing completion order must still produce `Quit\n`. Corrupting
the last chunk must yield one error and no `Qu` prefix.

Read asset 2 at `(0, 8)` to obtain `return 7`. For asset 3, `(0, 0)` succeeds
and `(0, 1)` fails. Neither issues payload I/O. A missing ID, wrong type or
stale expected revision fails even for zero bytes.

## Compatibility gates

The [frozen plain 1.0 bytes](../tests/asset_bundles/plain_v1.hpp) use the
[wire specification](asset_bundle_wire.md) and the inputs above. Independent
Python struct packing and FNV-1a calculations establish the expected bytes.
The 64-byte header shifts each physical offset by 32 bytes. A 96-byte ceiling
produces lengths 92, 68 and 76. At 100 bytes the final locale chunk fits exactly.
Freeze independent bytes before adding another profile. Keep expected inputs, decoded outputs, checks and
rejection cases alongside the versioned fixtures. Never regenerate expected
bytes with the implementation under test. Add new fixtures when a version
changes and retain earlier ones with explicit acceptance or rejection results.

Use one mutation per negative case. Recompute unrelated checks when testing
deeper validation. Failed builds leave the previous package intact. Failed
mounts leave its resolver intact. Failed reads publish no bytes.

| Case | Expected observation |
| --- | --- |
| Baseline rerun with shuffled inputs and completion order | Identical manifest and member bytes. No clear-text source strings in the fixture payloads. |
| Relocate, regroup or change the ceiling to 68 | Relocation preserves bytes. At 68 the third chunk fits exactly in the first file. All layouts preserve typed IDs, revisions and reads. |
| Compare loose, memory and bundled storage | Every valid range of the same logical input agrees. Compare a prepared record to its prepared bytes, separately checking source semantics. |
| Add a bounded optional minor extension | Accept and skip it. Reject unknown major, required flags, type, representation, transform or version, mixed packages and swapped headers. |
| Duplicate ID across files or mounts, missing target, wrong type or revision, dependency cycle, duplicate product role | Reject the candidate. Accept a derived product with a required edge back to its source. |
| Escape the root, alias a member, truncate a header, change a count, overlap a table, misalign a chunk, leave a gap, append bytes | Reject the mount. Also test integer wrap at the unsigned 64-bit boundary and narrowing to host sizes. |
| Flip a manifest byte or a stored byte, remove encoding or lie about decoded size | Reject bad metadata at mount. Reject bad payloads during full build validation and on affected runtime reads. |
| Reach a configured limit, then exceed it by one | Admit the valid boundary. Refuse excessive metadata, chunks, expansion, temporary or retained bytes without exceeding the budget. |
| Cancel between chunks, truncate a mounted file, replace the mount at equal revision, shut down during I/O | No stale publication. Drain accepted operations, reclaim reservations and retain already owned results. |
| Optional profiles | Baseline readers reject unsupported profiles. Enabled readers repeat the range matrix and reject corrupt compressed data, missing or wrong keys, modified metadata and bad tags without fallback. |

The [packaging commands](https://github.com/ocarizr/atlas-ui/issues/85) must
exercise the same contract from a relocated package without the source tree.
