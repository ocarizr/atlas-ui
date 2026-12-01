# ViewModel authoring content

`atlas::mvvm_content` reads/writes versioned ViewModel XML from/to memory and
generates native C++20 factories using the same independent runtime schema.
It links `atlas::mvvm` and pugixml and never opens application asset paths.

See [XML and factory contracts](../../docs/mvvm.md). The editor persistence service,
streamer acquisition and future packaging pipeline own their respective I/O.

Typed collections preserve item-field layouts, ordered records and full unsigned
keys through XML, generated factories and AVMP v2. Scalar-only AVMP v1 records
remain readable. See the [collection contract](../../docs/mvvm.md#typed-observable-collections).
