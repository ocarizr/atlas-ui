# ViewModels, bindings and authored definitions

[Editor behavior UX](editor_ux_behavior_study.md) defines the intended visual schema,
property-binding and widget Event-to-Lua workflow. Delivery owners are linked in the
[UX design index](editor_ux.md); the runtime contracts below remain authoritative.

`atlas::mvvm` owns reusable observable state and action/event protocols. It links
the diagnostics and result libraries. It has no UI, input, renderer, scheduler, editor or storage dependency.
`atlas::mvvm_content` adds XML authoring and C++ factory generation. `atlas::ui_mvvm`
adapts an independent model to UI properties and routed events. Consumers can use
the runtime and installed headers without either adapter. The
[UI authoring document](ui_authoring.md) selects model assets and stores the
named UI bindings used to wire each instance.

## Authoring and compilation

A ViewModel is data, not a required user-written C++ subclass. The editable
`definition` contains named fields/defaults, actions and events with ordered typed
parameters. An editor can add/remove fields or signatures by editing this data,
serializing it and compiling a replacement schema. Published schemas are immutable;
changing a definition does not silently mutate running instances.

```xml
<ViewModel version="1" name="hud">
  <Fields>
    <Field name="experience" type="integer" value="0" />
    <Field name="opacity" type="number" value="1" />
    <Field name="visible" type="boolean" value="true" />
    <Field name="title" type="text" value="Status" />
  </Fields>
  <Actions>
    <Action name="gain_experience"><Param name="amount" type="integer" /></Action>
  </Actions>
  <Events><Event name="closed" /></Events>
</ViewModel>
```

Fields, actions and events have separate name namespaces; names are unique within
each namespace. Identifiers use 1–128 ASCII bytes, start with a letter/underscore,
and contain letters, digits, underscores, dots or hyphens. Parameter names are
unique within a signature. Dots are literal name characters, not nested-object
traversal. Current scalar types are boolean, signed 64-bit integer, finite double
and UTF-8 text. Typed collections use those same scalar field types. Nested models,
computed properties and nullable types are not implemented.

`try_parse_xml` consumes borrowed UTF-8 bytes provided by the streamer/caller. It never
opens a path. `try_write_xml` returns canonical UTF-8 for an editor persistence service.
The current streamer remains read-only. Parsing rejects unsupported versions,
unknown/duplicate attributes or groups, unexpected text/elements, DTDs, processing
instructions, malformed Unicode, invalid scalar spellings and exceeded bounds.
Canonical writing preserves declaration order, integer extremes, text escapes and
finite double values, including negative-zero default bits.

Checked calls publish only complete values. The returned `content_error` identifies
the failure phase, retains a byte offset for malformed input and carries the
underlying `schema_error` for semantic failures. `mvvm::try_compile` validates
the same budgets and names before publishing immutable metadata. Use
`try_parse_xml`, `try_write_xml` and `try_compile` for authored inputs. The
convenience factory `compile` returns a schema with `valid() == false` if
construction fails. A model can reject a bounded reservation through
`runtime_limits::admit_storage` before using its supplied memory resource.
Process-wide allocation failure remains outside these contracts.

```cpp
const auto authored = atlas::mvvm_content::try_parse_xml(xml_bytes);
if (!authored.has_value()) { return false; }
const auto compiled = atlas::mvvm::try_compile(*authored.value_if());
if (!compiled.has_value()) { return false; }
const auto& schema = *compiled.value_if();
auto model = std::make_shared<atlas::mvvm::view_model>(
    schema, atlas::mvvm::runtime_limits{}, shared_memory, diagnostics);
if (!model->valid()) { return false; }
const auto experience = schema.field("experience"); // Resolve once during wiring.
if (!model->begin_frame(frame) || !model->set(experience, std::int64_t{10}) ||
    !model->flush()) { return false; }
const auto current = model->integer(experience);    // Checked indexed column read.
```

Include `atlas/mvvm_content/document.hpp` for authoring and
`atlas/mvvm/view_model.hpp` for runtime-only use. Linking `atlas::mvvm_content` is
unnecessary for a consumer that only calls compiled factories.

## Runtime layout and identity

`compile` copies and validates a definition into a shared immutable schema with
name indexes and per-type offsets. Resolve names to field/action/event handles at
setup. Instances use separate dense boolean-byte, integer, double and PMR-string
columns; a typed read checks owner, schema identity, index and type, then loads its
column. It performs no name lookup, XML interpretation or generic value boxing.
Model `read` returns an optional owned variant and copies text. Typed accessors
return optional values, including a borrowed `text` view valid until a commit
changes that field.

Handles identify one compiled schema in this process. Instances sharing that
schema can use the same handles while retaining independent values. Recompiling
the same authored content creates a new identity; old handles fail validation.
These identities, offsets and native pointers are not serialized asset IDs or a
portable binary-file ABI. Persistent asset identity remains the catalog's concern.

## Actions, events and synchronization

Observers implement `on_notify(notification, view_model&)`. Register against a
field, action or event; action/event signatures validate arguments without implicit
coercion. Immutable schema `validate` can check a protocol during editor/adapter
wiring before a frame exists. Native behavior and the [Lua observer](scripting.md)
use the same interface. Action definitions declare protocols; behavior implementation
belongs to their consumers, independently of editor authoring.

All mutable access, callbacks, subscription cleanup and destruction occur on the
instance owner. Schemas may be read concurrently after safe publication. Workers
must not read a mutable instance or call `set`; pass explicit immutable work inputs
and collect results at a later owner boundary. The model creates no scheduler or
per-property job. Heavy work belongs to joined job phases outside serial dispatch.

`begin_frame` requires an increasing nonzero ID and a drained healthy queue. A
frame may have several explicit `flush` boundaries. Setters queue demands;
callbacks read committed values and append later demands. Recursive flush,
reset/frame reentry and adding subscriptions during dispatch are rejected.
Unsubscription is idempotent and may occur in a callback, immediately suppressing
later deliveries. Reused subscription storage preserves registration order and
does not reuse tokens.

Adjacent pending writes to the same field coalesce to the last value. Distinct
values count as conflicts and produce bounded warning details. Ordered `add_integer`/`add_number` demands preserve every delta and reject overflow
without changing the field. Use these for independent XP/damage-style increments;
reading a committed value and queuing several absolute replacements does not
compose those read/modify/write operations. Signals and relative operations separate
write segments; callback-generated writes cannot rewrite the notification being
delivered. Equal committed values produce no field notification. Every explicit
action invocation/event emission remains ordered, even with identical arguments.
Notification spans are borrowed only for that callback; forwarding them through
`invoke`/`emit` makes an owned queue copy. Rvalue field payloads move into the queue.

Frame-wide command, argument, text-payload and callback budgets bound feedback
cycles. There is no recursive observer traversal or automatic deferral to another
frame. Healthy observers are attempted for an already committed notification even
after another observer fails, within the callback budget. The original failure
propagates, unprocessed demands are discarded and further writes/flushes require
explicit `reset`. Already committed values and arbitrary observer effects are not
rolled back. Retire a faulty observer, reset, then begin a newer frame; exhausted
frame budgets are not reset by recovery. Subscription tokens belong to one model
instance and remain invalid in another instance even with a shared schema.

## Typed observable collections

A `collection_definition` declares an independent named collection, an ordered
fixed item-field layout and initial `item_record` values. Each record supplies
all fields in layout order with exact types. Field defaults declare types and
provide authoring defaults; omitted record values are rejected. Empty layouts
and empty collections are valid. Resolve `schema.collection(name)` and
`schema.item_field(collection, name)` once during wiring; `item_type` validates
an item-field handle independently of scalar fields.

```xml
<Collections>
  <Collection name="inventory">
    <Fields>
      <Field name="count" type="integer" value="0" />
      <Field name="label" type="text" value="" />
    </Fields>
    <Items>
      <Item key="42"><Value type="integer" value="3" /><Value type="text" value="Book" /></Item>
    </Items>
  </Collection>
</Collections>
```

`Collections` is an optional group in ViewModel XML version 1. Collection names
and each collection's field names have separate namespaces. Item keys are nonzero
unsigned 64-bit application identities, unique within one collection. They are
serialized exactly and never converted through double. Runtime `item_handle`
also carries model instance, schema/collection and insertion generation. Moving,
replacing or changing fields preserves identity. Removing and reinserting the
same key creates a new generation; old handles cannot address the new item.

`capture(collection)` returns a cheap shared immutable `collection_view`. Ordered
`item(position)` is O(1); `find(key)` uses a sorted numeric index. Typed reads
validate the complete identity and layout. A stale, foreign or mismatched
slot produces an empty optional. Generic collection reads return a borrowed
pointer, or null when the lookup fails. A retained view owns its schema, record values and shared
PMR lifetime independently of the model. It may be safely published to workers;
mutable model access remains owner-only. The final capture release deallocates
through its injected PMR: use a thread-safe resource for cross-thread last release,
or join worker captures before releasing the owner's retained version. Borrowed
values/text live as long as the capture retaining them. Old snapshots retain
removed items and previous values.

```cpp
const auto inventory = schema.collection("inventory");
const auto count = schema.item_field(inventory, "count");
const auto before = model.capture(inventory);
const auto book = before.find(42);
model.begin_frame(frame);
const std::array edits{
    atlas::mvvm::collection_edit::set(book, count, std::int64_t{4}),
    atlas::mvvm::collection_edit::move(book, 0)};
model.submit(inventory, edits);
model.flush();
```

`submit(collection, edits)` admits one atomic transaction into the existing owner
queue. Edits execute in input order against a private candidate, including pending
transactions for the same collection. Insertion takes a complete keyed record;
remove/move/replace/set take a live item generation. Move positions are final
positions, insertion permits the end position, and invalid positions/keys/types
reject the entire transaction. Replacement preserves key and generation. The
API uses separate scalar-command and collection-edit batches; it does not promise
atomic publication across those two batch types or across several collections.

All validation, candidate allocation and event allocation happen before admission.
Failure preserves previously queued work, committed state and frame counters;
insertion generations are never reused, including after rejected/cancelled work.
Successful admission counts every edit against the existing frame command budget,
every supplied value against the argument budget and supplied text against the
payload budget. Equality suppression still consumes admission budgets. Collection
transactions also separate scalar coalescing segments. `reset` cancels pending
transactions without notifications or budget replenishment.

`subscribe(collection, observer)` shares the scalar subscription limits, tokens,
owner affinity and teardown rules. On flush, the complete snapshot is published
before the first callback. One `notification_kind::collection` notification has
empty scalar arguments and a borrowed `collection_notification` pointer containing
before/after captures and ordered inserted/removed/moved/replaced/field-changed
records. Payload reads use the whole-transaction captures. Positions describe
the intermediate state before/after each edit; an
absent insertion/removal position is `size_t` max. The field handle is meaningful
only for field changes. Equal writes, equal replacements and unchanged moves
produce no change record. An entirely unchanged transaction has no notification.
Callbacks may copy either capture and enqueue later work. They may unsubscribe,
but cannot subscribe, reset, begin a frame or recursively flush during delivery.

A callback failure follows the existing bounded dispatch contract: attempt healthy
observers within the callback budget, retain the complete committed transaction,
discard later work and require explicit reset. Snapshots do not roll back arbitrary
observer effects. The model owns no private scheduler and has no UI dependency;
repeated widgets are a separate consumer.

Schema defaults permit 256 collections, 4096 items and 65536 scalar values per
collection snapshot. Hard ceilings are 4096, 65536 and 1048576 respectively.
Scalar and all collection-field declarations together share `max_fields`; text
values retain the scalar text limit. Retained snapshots are consumer-owned memory,
so retaining many versions multiplies that bounded per-version cost. Each admitted
transaction currently copies its collection, then rebuilds the sorted key index;
this is O(items * fields + items log items), plus O(items) identity lookup and up
to O(items * fields) movement per edit. It allocates PMR identity/value/index/change
storage. Shared control blocks,
schema metadata and boundary strings use standard allocation. Capturing and reading
an existing snapshot do not allocate. This implementation favors explicit ownership
and atomicity; it does not claim constant-time mutation or allocation-free updates.

## UI adapters

`binding_session` retains a model, borrows a live owner tree and owns its field
subscriptions. `binding_definition` stores a source name, target property and
one-way/two-way direction; the caller separately resolves the authored UI element
to a live handle. Names compile once. Model notifications mark matching bindings
dirty, using one observer subscription per distinct source field. No model callback
mutates the UI directly, and weak observer links prevent ownership cycles.

At an explicit boundary, `publish` preflights dirty source values and target
generations, then writes into the tree's open command frame using a caller-reserved
nonzero producer ID. Removed/reused elements retire their bindings. Visibility
requires boolean; width/height/opacity require numeric sources. Integer conversion
must be exact in float; doubles explicitly narrow to UI float, with overflow and
property-domain checks. Text bindings validate up to 4096 UTF-8 bytes. Duplicate target
properties in one adapter are errors. Two-way `write_back` queues an explicit model
demand; it rejects implicit truncation, invalid types and automatic-size sentinels.
Equality suppression prevents repeated equal writes from causing an echo loop.

`action_handler` is a generic retained UI input handler. Data descriptors map routed
event kind/stage, or a semantic input action ID/phase, to a named ViewModel action
and typed constant arguments. Setup validates protocols before registering with the
input session. Dispatch only queues matching actions; focus/capture/widget policy
remains in UI. It creates no custom native class per authored ViewModel.

Checked owners use `try_begin_frame` to reject stale frames and queued work
without clearing the current state, and `try_read(name)` for optional scalar
lookups. `try_flush` reports invalid entry, arithmetic overflow, callback budget
exhaustion or publication failure. An admitted dispatch failure retains
committed values, discards pending work and requires an explicit reset.

An application can begin the model frame, process UI input/lifecycle events, flush
model demands, publish dirty bindings, seal/apply UI commands and join dependent
layout/paint work. Repeat this sequence at chosen sync points. `input_session`
already opens the tree's command frame. Conversion and capacity checks cover
the entire dirty group before its first write. On overflow, earlier producers'
commands remain intact and the bindings stay dirty for retry. Sealed writes still
count against the frame. Use `try_publish()` to distinguish `command_capacity::commands`
from `command_capacity::batches` and defer the group. A clean group returns
`available` without needing a batch. `publish()` returns false on overflow. Both entry points still enforce owner and value conversion rules.

UI XML persistence of these descriptors belongs to
[#75](https://github.com/ocarizr/atlas-ui/issues/75). [Lua behavior](scripting.md)
uses this runtime; visual authoring belongs to
[#77](https://github.com/ocarizr/atlas-ui/issues/77).

## Native factories and packaging boundary

The standalone `<atlas/mvvm_content/prepared.hpp>` API encodes authored definitions
and decodes immutable schemas with the same validation used by XML. The `AVMP`
v1 envelope carries typed defaults and ordered action/event protocols; records with
collections use AVMP v2. Decoding retains v1 compatibility. Embedded UI models
with collections use AUIP v12, while previous UI records retain their versions.
Runtime instances built from the same decoded schema share its metadata and own their
state. The prepared UI format embeds these definitions and checks their typed
asset IDs and revisions through the runtime catalog.

`try_encode_prepared` and `try_decode_prepared` distinguish `prepared_error`
from `mvvm::schema_error`. The former retains the absolute byte offset and
field bound. The latter reports a complete definition rejected by compilation.

`try_generate_factory_cpp(definition, "make_hud")` returns a checked result
containing C++20 source defining
`atlas::generated::make_hud(runtime_limits, shared_memory, diagnostics)`.
The factory borrows runtime limits by const reference. Regenerate factories
and rebuild callers together. Compiling
it produces a function returning an owning `std::unique_ptr<view_model>`. The
instance is never copied or moved; callers can promote ownership to `shared_ptr`
when an adapter needs to retain it. It does not call an XML
parser or require XML bytes at runtime. It constructs/indexes a validated schema
once per factory, then creates independent instances with the same runtime layout.
Factory identifiers are constrained; text uses unambiguous byte escapes and double
defaults use exact bit reconstruction. Schema limits are carried into generated
construction. A build test generates a real translation unit from XML, compiles it
and compares the resulting model with interpreted construction.

Packaging can map catalog identities to generated native factories alongside
versioned binary content. The prepared definition stores authored data. The
factory constructs schema metadata and fresh instances through the same MVVM
entry points.

## Bounds, diagnostics and performance

Defaults allow 4096 fields, 1024 actions and events each, 32 parameters per signal
and 64 KiB per text value. XML defaults to 1 MiB. Runtime defaults reserve 256
commands, 1024 queued argument values, 256 subscriptions, 256 KiB text admission
and 4096 callback attempts per frame. Tune limits for the number of live instances;
the reserved capacities are not free or equivalent to a native struct's footprint.

The injected shared PMR owns instance columns, command/observer metadata and UI
publication scratch. Immutable schema metadata, observer objects, generated schema
setup and owned boundary `std::string` payloads have separate allocation costs.
Text growth can allocate; generic reads copy text. Numeric update tests reject PMR
allocations after setup and verify cleanup. Notifications use direct per-slot
observer chains, avoiding a scan of unrelated model subscriptions.

Profiling covers compilation, instance creation, flush, callbacks, XML/codegen and
UI publication/action mapping. Failures/coalescing conflicts use diagnostics;
typed reads have no per-read logging/profiling. Profiling follows the common
`ATLAS_PROFILING=auto|on|off` policy.

`atlas_mvvm_benchmark` reports cached-slot/name lookup time, numeric update/notify
time and PMR peak bytes for a fixed 64-field workload. Additional JSON records
measure collection transaction latency, PMR allocations per transaction and peak
bytes for 1, 64, 1024 and 4096 items, retaining an older snapshot throughout.
`--verify` checks semantics, bounded memory and cleanup without timing gates. It
does not measure whole-process memory, arbitrary callbacks/text workloads, total
retained-version growth, renderer performance or parity with a handwritten native
struct. Measurements are descriptive and hardware-dependent.
