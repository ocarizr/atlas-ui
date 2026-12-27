# ViewModel authoring content

`atlas::mvvm_content` reads/writes versioned ViewModel XML from/to memory and
generates native C++20 factories using the same independent runtime schema.
It links `atlas::mvvm`, `atlas::result` and pugixml and never opens application asset paths.

See [XML and factory contracts](../../docs/mvvm.md). The editor persistence service,
streamer acquisition and future packaging pipeline own their respective I/O.

Typed collections preserve item-field layouts, ordered records and full unsigned
keys through XML, generated factories and AVMP v2. Scalar-only AVMP v1 records
remain readable. See the [collection contract](../../docs/mvvm.md#typed-observable-collections).

## Checked authoring

`try_parse_xml`, `try_write_xml` and `try_generate_factory_cpp` return a complete
value or a `content_error`. The fixture tool reads at most one byte beyond its
input budget and validates the document and factory name before opening the
destination. The generated C++ factory retains its runtime signature.

## Prepared wire admission

`try_read_prepared` returns an owned definition only after the envelope,
field limits, UTF-8, scalar encodings and exact extent have passed. Its
`prepared_error` identifies the first cause, absolute byte offset and
applicable bound. Structural success does not compile a schema. Call
`mvvm::try_compile` for semantic checks or use `try_decode_prepared` to check both
layers in one operation.

The shared archive stops at the first error. `try_seal_prepared` refuses to
checksum a partial writer. `try_encode_prepared` checks semantic and wire limits.
Editor, UI and offline cook callers can reject malformed input before publishing
a replacement or writing an artifact. Allocation failure remains outside the
checked contract. Standalone and embedded definitions use the same field order.
