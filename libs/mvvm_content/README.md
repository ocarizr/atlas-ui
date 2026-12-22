# ViewModel authoring content

`atlas::mvvm_content` reads/writes versioned ViewModel XML from/to memory and
generates native C++20 factories using the same independent runtime schema.
It links `atlas::mvvm`, `atlas::result` and pugixml and never opens application asset paths.

See [XML and factory contracts](../../docs/mvvm.md). The editor persistence service,
streamer acquisition and future packaging pipeline own their respective I/O.

Typed collections preserve item-field layouts, ordered records and full unsigned
keys through XML, generated factories and AVMP v2. Scalar-only AVMP v1 records
remain readable. See the [collection contract](../../docs/mvvm.md#typed-observable-collections).

## Prepared wire admission

`try_read_prepared` returns an owned definition only after the envelope,
field limits, UTF-8, scalar encodings and exact extent have passed. Its
`prepared_error` identifies the first cause, absolute byte offset and
applicable bound. Structural success does not compile a schema. Call
`mvvm::compile` for semantic checks or use the legacy `decode_prepared`.

The shared archive stops at the first error. `try_seal_prepared` refuses to
checksum a partial writer. The vector-returning encoder retains a compatibility
exception for rejected output. Allocation and semantic compilation may still
throw. Standalone and embedded definitions use the same field order.
