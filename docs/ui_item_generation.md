# Homogeneous widget generation

Implementation contract for [issue 184](https://github.com/ocarizr/atlas-ui/issues/184).
The first delivery generates a bounded set of widget entries from a
typed collection, shared by vertical stacks, horizontal stacks and grids.
The second delivery adds opt-in vertical virtualization with explicit exact heights. Native realization,
XML/prepared descriptors and instance composition share the contracts below.
The editor exposes transactional settings and read-only realized entries;
[Release measurements](ui_item_generation_measurements.md) compare the native
realization layer with explicitly constructed nested cells.

## Native realization layer

`<atlas/ui_content/item_generation.hpp>` provides `generation_session` over a
borrowed idle tree and input session. Register empty vertical/horizontal stack or
grid hosts with a model, resolved collection, factory and capacity policy. One
session publishes every dirty host atomically. An overload accepts a schema and
immutable capture without retaining a mutable model or installing a subscription.
`replace` admits the next immutable capture. Even an empty capture retains its
collection layout identity and must match the declared source.

`entry_factory::create` constructs a fresh subtree and bounded resources on the
owner. `refresh` converts captured values into the private draft without changing
retained entry state or other owners. Use `entry_context::name` and `find` for
scoped descendant IDs, `bind` for input handlers and `retain` for cleanup leases.
The factory must modify only its own subtree and must not retain the context or
draft tree. Arbitrary external effects cannot be rolled back.

`<atlas/ui_mvvm/item_binding.hpp>` compiles an item-field binding with an explicit
typed absent value. `read` uses either a full item identity or absence; explicit
`write_back` checks the current source insertion before admitting a collection
edit. The owner must also validate the active entry ticket before reverse use.

Call `synchronize` after model flushes, input end and application of prior scalar
commands, before the next layout/input capture. Call `restore_focus` after that
input frame begins and before routing events. Unchanged source publications keep
their entry handles; removal, reinsertion and present/absent transitions retire
state. Completion handling must check `accepts(ticket)` and any independent asset
mount/request stamps in the same non-reentrant owner operation as application.
Physical handles alone do not validate speculative or recycled entry bindings.

Authored instances resolve a host through `generation_host(id)` and expose the
session through `generated()`. `find(ticket, local_id)`, `model(ticket, context)`
and the scoped `write_back` overload validate the live association. Use
`entry_elements(ticket)` and `texture(ticket, local_id)` for host presentation.
`accepts_texture` also validates the expected asset, revision and original mount
against the active catalog. Apply a successful completion without reentering the
owner between validation and mutation. `generated_revision()` lets cached hosts
detect successful publications, including paint-only changes.

`construction::widgets` and `model_schemas` supply typed prepared/native inputs.
`immutable_collections` overrides a named collection route with an immutable
capture sharing the resolved schema layout. Two-way item bindings are rejected
at wiring in this mode; entry-local scalar models remain independent mutable
state. Replace that capture with `generated().replace`. The override does not
mutate the named model's own collection. Borrowed construction tables outlive the
build; captured views and compiled descriptors retain their data afterward.

`synchronize_generated` publishes between input/command frames and
`restore_generated_focus` runs after input capture. The Flow viewport uses these
boundaries automatically. Collection callbacks and local scalar observers only
mark dirty state. Entry Lua behaviors share the instance's physical interpreter
and use scoped model registrations retired after input cleanup. Context and Lua
limits remain independent admission bounds. Host events needing an entry-local
model require `construction::dispatch_entry_event`; ordinary model actions bind
directly to the entry-local model.

Limits bound aggregate hosts, cells and selections, and per-cell nodes, input
bindings and leases. Tree/input limits additionally bound the complete host tree
and pending retirements. PMR owns candidate transport and UI staging; scoped names,
shared ownership control blocks and factory resources also allocate outside PMR.
Factory-owned resource bytes require a separate host budget. Candidate and retired
leases can coexist until input lifecycle cleanup. Destruction makes handlers
inert, invalidates the session and unsubscribes its sources without callbacks;
the tree/input must outlive the session and complete their own orderly cleanup.

## Virtual generation

Set `generation_policy::virtualization` on an empty vertical-only scroll host.
Choose a positive fixed outer `height`, or a numeric collection `height_field`.
Exactly one is required. Variable-height explicit empty cells also require a
positive `empty_height`; with fixed heights, zero inherits the fixed height.
Homogeneous widget type alone never implies equal height. Invalid, nonfinite,
nonpositive or unrepresentable source extents reject the whole publication.

```xml
<ui version="4" kind="menu">
  <model name="inventory" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"/>
  <entry-template name="card" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/>
  <element id="items" panel="scroll">
    <generate template="card" model="inventory" collection="records"
              capacity="dynamic" empty="available" virtual="vertical"
              row-height="20" overscan="2"/>
  </element>
</ui>
```

Use `height-field="height"` instead of `row-height` for typed per-record extents.
Only virtual documents require XML v4 and AUIP v14. Ordinary generation retains
XML v3/AUIP v13; older presentation encodings retain their existing versions.

One canvas provides the complete logical extent to ordinary scrollbars. Each
realized cell adds one clipped outer wrapper around its ordinary widget subtree;
the wrapper fixes the cell's authoritative height without replacing widget-local
layout. Intersections use half-open bounds plus `overscan` rows on each edge.
Zero-height viewports realize no entries. Oversized visible windows fail admission
instead of silently omitting visible data. `max_cells` bounds aggregate realized
entries; `max_logical_cells` independently bounds aggregate logical cells at 65,536
by default. Configure the source schema's collection limit separately.

Fixed uniform extents use arithmetic geometry. Variable extents retain O(N)
numeric metadata and are rebuilt after collection notifications. Scroll-only
updates reuse the geometry index. No offscreen widget, local ViewModel, Lua
registration, measurement subtree, storage read or per-item worker is created.
The existing virtual-list geometry and visible-range admission are shared, while
publication remains one transaction across every generated host.

Native hosts call `set_viewport(host, {.height = height})` with the height inside scroll padding before
`synchronize`. Authored instances call `measure_generated(layout_snapshot)` after
initial layout, then recalculate layout once if it returns true. Do this between
input frames, after prior commands have been applied. Flow viewports, editor
previews and tool panels apply this boundary automatically. `statistics` reports
the last successfully published logical/realized counts, first index, extent and
offset. `entries` enumerates only realized widgets.

Focus, selection and source anchors use full insertion identities, independently
from geometry ordinals. `request_focus` reveals an admitted present record;
Up/Down/Home/End and configured semantic actions navigate logical present cells.
Offscreen focus uses the viewport proxy. Moving focus outside releases the logical
bookmark. Removing a focused record selects the next old ordinal, clamped at the
end; removing all records clears the identity and restores the viewport once.
Source changes preserve the leading identity and within-cell displacement, with
bottom pinning and ordinal fallback after removal. Input skips physical-anchor
compensation for this managed viewport.

Intersections retain widgets and local state; eviction retires them with fresh
tickets on re-realization. Persist durable edits in the source model. Retired
handlers retain resources only through required input cleanup, and cannot act on
a new occupant. The viewport exclusively owns navigation input; place authored
actions, scripts and interactive controls inside the widget or an outer ancestor.
Authored virtual viewports reject their own interaction, event, drag and Flow
control routes. Horizontal stacks and grids retain bounded ordinary generation.

## Existing integration points

[Typed collections](mvvm.md#typed-observable-collections) provide immutable
captures, stable `mvvm::item_handle` identities and atomic owner notifications.
An item handle includes the model instance, collection, key and insertion
generation. A field update or move preserves identity; removal and reinsertion
with the same key creates a new identity.

[UI authoring](ui_authoring.md) provides typed widget assets, private candidate
construction, prepared descriptors and scoped generated subtrees.
`ui_mvvm::binding_session` binds scalar model fields; the separate
`item_binding` adapter compiles collection-field conversion and reverse demands.

[Virtual lists](ui_virtual_lists.md) provide private tree/input transactions,
bounded realization and completion tickets. Their geometry contract is vertical
and requires exact row extents. Generation must neither infer equal sizes from a
shared template nor route horizontal stacks and grids through this API.

## Responsibility boundaries

| Owner | Responsibility |
| --- | --- |
| `mvvm` | Collection schema, immutable values, item identity, edits and notifications. |
| `ui_mvvm` | Compile typed item-field bindings; stage property values and explicit reverse writes. |
| `ui_content` | Resolve widget assets, instantiate scoped subtrees and coordinate collection publication. |
| `ui` | Tree/input transaction primitives, existing stack/grid geometry and focus routing. |
| Editor | Author generation settings, retain undo/recovery state and construct an independent preview. |

No new library is required. Any added targets, dependencies or labels must be
registered in `.ci/components.yaml`. The `ui` library must remain independent of
MVVM, content, storage and editor implementations. Generalize its private
tree/input staging behind a bounded subtree transaction API; content code must
not include `ui/src` headers or reach into EnTT.

A generator exclusively owns the host's direct child sequence. Authored children
remain available in the existing heterogeneous mode. Mixing authored children
with generated entries in one host is rejected; authors can place a header and
the generated host in an outer panel. The existing panel determines geometry.

## Capacity and empty cells

Let `S` be the captured source count and `N` the fixed capacity.

| Capacity | Empty policy | Logical cells | Present records |
| --- | --- | ---: | ---: |
| Dynamic | Available only | `S` | `S` |
| Fixed `N` | Available only | `min(S, N)` | `min(S, N)` |
| Fixed `N` | Explicit cells | `N` | `min(S, N)` |

Dynamic capacity with explicit empty cells is invalid because it has no empty
target count. Fixed zero always produces zero cells. Fixed capacity never
displays records after the first `N`. A source with zero records therefore
produces zero cells or exactly `N` empty cells, according to this table.
For `N=10` and five records, explicit mode produces ten cells with five absent
records; available-only mode produces five cells.

Dynamic count is still bounded by admission limits. Reject an update exceeding
the limits and preserve the last publication; do not silently truncate it.
An entry can measure differently from another entry using the same template.
Uniform extents require a separately validated geometry contract.

An empty cell uses the same template with `present=false`, no item handle and no
readable item fields. It never fabricates an application key or substitutes field
defaults as a missing record. A present record whose text is empty still has
`present=true`. Each item-field binding supplies a typed absent value, validated
even if the initial collection is full. This permits deterministic disabled or
blank presentation without evaluating a nonexistent record.

## Authoring schema

Use document-local template aliases and one generation declaration on the host.
The following XML v3 syntax makes the presentation
kind explicit, including legacy `ui`. Existing v1/v2 sources retain their readers
and encoding behavior.

```xml
<ui version="3" kind="menu">
  <model name="inventory" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"/>
  <entry-template name="card" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/>
  <element id="items" panel="vertical">
    <generate template="card" model="inventory" collection="records"
              capacity="fixed" count="10" empty="explicit"/>
  </element>
</ui>
```

The selected asset must have catalog type `widget`. Its item contract
declares the required field names/types without a live source instance:

```xml
<ui version="3" kind="widget">
  <item-context name="entry">
    <field name="width" type="number"/>
    <field name="shown" type="boolean"/>
  </item-context>
  <element id="card" panel="overlay">
    <bind-item context="entry" field="width" property="width"
               mode="one-way" absent="0"/>
    <bind-item context="entry" field="shown" property="visible"
               mode="two-way" absent="false"/>
  </element>
  <element id="decoration" parent="card" panel="leaf"/>
</ui>
```

`capacity="dynamic"` forbids `count` and requires `empty="available"`.
Fixed capacity requires an unsigned count and an explicit empty policy. Unknown
attributes, duplicate declarations and incompatible field/property types fail
validation. Each required field must resolve in the source collection; extra
source fields are permitted. Resolve names once to collection/item-field handles.

Model names, template aliases, template-local element IDs and item-context names
are separate case-sensitive namespaces, using existing authored name limits.
`bind-item` cannot accidentally resolve a scalar model field of the same name.
Add an explicit `bind-present` boolean binding for the presence state; it cannot
be two-way. Regular model bindings retain their current explicit model context.
Selection and focus are owner state, not implicit writable collection fields.
The first widget item contract has exactly one named item context. Item binding
supports the same property conversions as the scalar adapter; this proposal does
not add text rendering, expression evaluation or asset-reference field types.

Template descendants can contain ordinary nested panels and controls. Local
boundary, focus and scrollbar references resolve within that entry. Named models
declared by a widget create independent instances per entry; dependencies and
immutable schemas can be shared. No implicit lookup into the enclosing screen's
models is allowed. Future host-context imports require explicit declarations.
Recursive widget inclusion and nested generators are rejected in the first
delivery. An entry's compiled subtree can contain nested children of arbitrary
supported panel kinds, subject to aggregate node and ancestry limits.

Public native descriptors represent the same template aliases, generation policy,
item contract and absent values. Prepared records embed the validated widget
dependency closure and its revisions. Ordinary generation selects AUIP v13;
virtual extent policies select v14. Previous readers and unchanged encodings are retained.
Native/prepared construction must use the same validator and entry compiler,
without interpreting runtime XML or serializing descriptors through XML.
Native construction also accepts an immutable `collection_view` plus its schema
contract as a read-only source, without an observer or reverse-write target.
Replacing that capture uses the same staging path. Observable XML sources resolve
the named model/collection and capture it at each dirty publication. Two-way
bindings against an immutable-only source fail during wiring.

## Entry context and identity

Retain one immutable collection capture per published generator, rather than one
capture per field binding. An entry context borrows that publication's capture
and carries an optional full item handle. Explicit reverse writes submit
`collection_edit::set` to the original model. They validate the complete current
handle, field type and active binding generation; an absent or retired context
rejects the write without enqueuing a collection edit.

Logical cell identity is a tagged union:

- Present: generator instance plus full `mvvm::item_handle`.
- Empty: generator instance plus fixed slot ordinal in a separate empty namespace.

Reordering preserves present identity regardless of position. A still-empty slot
keeps its identity across updates. Transitioning between present and absent
retires the old entry and constructs fresh local state. Empty slots never appear
in selected-item results or expose an `item_handle`.

Each entry also has a monotonic binding generation and physical root handle.
Generated descendants are addressed through `(cell identity, template-local ID)`,
using a scoped lookup API. Do not concatenate unbounded runtime IDs into the
document's authored ID namespace or make `instance::find` ambiguously return one
of several template copies.

Retain an unchanged entry's physical subtree, handlers and local model instances
through reorder and item-field updates. Field updates prepare new property values
against the new capture. A template revision change replaces affected subtrees.
Retirement drops local state; the generator has no unbounded cache of removed
items. Durable application state belongs in the source model.

## Owner publication and failure

Collection callbacks only mark their generator dirty. They must not construct
widgets, subscribe again or mutate tree/input state during model dispatch.
After all relevant model flushes, capture the latest source once. Several source
transactions before this boundary may coalesce into one UI update. MVVM
publication is already committed and is not rolled back by a UI failure.

Add an explicit generated-content synchronization boundary after prior UI
commands have been applied and input has ended, before the next snapshot/layout
and input frame. It is separate from today's `instance::synchronize`, which
queues scalar binding commands in an open frame. At this boundary:

1. Capture dirty sources, resolve capacities and preflight combined limits.
2. Stage structural differences, entry contexts, converted properties, resource
   leases and input registrations in a private candidate.
3. Preserve retained handles; stage exact sibling order and resolve local links.
   Reserve all retirement and notification storage before publication.
4. Recheck cancellation and mount/template revisions. Join any admitted jobs.
5. Publish tree, binding tables, contexts, input registrations and focus intent
   through an allocation-free commit with no user callbacks.
6. Deliver deferred lifecycle cleanup at the normal input boundary. Release
   retired subscriptions and leases only after their last cleanup use.

Stage all dirty generators in the owning instance together, so a failed host
cannot leave another host showing half of that synchronization. This does not
promise a cross-model MVVM transaction. Scalar writes already applied at the
preceding boundary are outside this generated-content transaction.

Allocation, conversion, asset resolution, admission or cancellation failure leaves
the previous generated publication intact and the generator dirty for retry.
Burn attempted element/binding generations even when staging fails. Diagnostics
identify the host, template, field and failure category with bounded details.
Host teardown unsubscribes observers, invalidates tickets and cancels/joins work
before destroying borrowed tree/input or allocator state. No implicit user
callbacks run from destructors.

## Focus selection and delayed resources

Track focused item and template-local descendant ID as a logical bookmark.
Retained entries keep physical focus during reorder. When the focused item is
removed or excluded by fixed capacity, choose the present entry at its old index,
or the last present entry if that index is past the end. With no present entries,
return focus to the host; explicit empty cells are noninteractive in this first
delivery. Restore focus after the next input frame begins and before routing.

Keep selected full item handles in a bounded owner set, independent of focus.
Reorder and field updates preserve selection. Source removal or replacement of
the collection instance removes selection; a same-key reinsertion is not selected
automatically. Fixed-capacity exclusion can retain selection while the item still
exists, subject to the selection budget. Report visible and source selection
separately so hidden selections are explicit.

An async completion carries generator identity, cell identity, binding generation,
physical target generation and asset mount/revision stamp. Validate all fields
and apply on the owner in one non-reentrant operation. A field update that changes
an asset dependency also invalidates that dependency's request generation.
Cancellation alone does not establish freshness. Late results for removed,
recycled, failed-stage or superseded-asset entries must release their resources
without changing the live entry. Storage continues through the streamer.

## Budgets and scheduling

`construction::generation` defaults to 64 hosts, 256 aggregate cells, 32 nodes,
32 input bindings and 32 resource leases per cell, 512 simultaneously retained
local models, 64 event declarations per cell and 256 selected identities.
Tree/input admission also includes authored nodes and pending retirements. Local
model and Lua limits account for old and new publications coexisting. Checked
multiplication rejects oversized tree reservations before construction.

These count limits are not a retained-byte, staging-byte or whole-process memory
quota. PMR staging uses the supplied allocator; a host needing a strict byte cap
must supply a bounded resource and separately budget factory resources, Lua,
standard-heap metadata and streamer requests. Generation itself admits no
per-entry storage reads or background jobs.

Use one source subscription per generator and compiled per-entry binding tables,
rather than a subscription per item field. Keep at most the published capture
and one candidate capture per generator; consumers retaining other captures have
separate MVVM storage costs. Shared immutable schemas/templates do not eliminate
the cost of per-entry local model instances, text or resource leases.

Mutable state and VM callbacks stay on the owner. Initially prepare entries
serially; use the injected dispatcher only after measurement establishes a
crossover for coarse immutable conversion/metadata work. No private worker pool
or per-item job/thread is introduced. PMR and diagnostics follow the existing
shared service contracts; account separately for allocations outside PMR.

## Editor controls

Select **Item generation...** in the inspector. Add a widget alias and a typed
ViewModel through the asset panel's **Assign** command, then select the alias and
model/collection route in the generator settings. Choose authored/generated mode,
dynamic/fixed capacity, fixed count and the empty policy. Controls paginate within
the panel. **Apply** validates the template's required fields against the selected
collection and publishes one undoable revision. A rejected setting leaves the
previous source and preview intact and appears in the editor status.

**Virtual: vertical** enables exact-height scrolling. Cycle **Extent** between
fixed height and the selected collection's numeric fields; adjust row/empty
heights and overscan with the adjacent controls. Apply converts an ordinary
vertical host to a vertical scroll host in the same undoable revision. Disabling
virtual mode restores an ordinary vertical host. Horizontal/grid hosts require
an explicit compatible panel choice. Logical and realized counters are read-only.

Remove authored children before enabling generation. Generated hosts reject
ordinary Add child and hierarchy reparent operations. The inspector lists realized
cell ordinals and present application keys or explicit absence; these copies are
read-only and never become persisted host children. **Open widget template** opens
the reusable widget source as a separate document. Its standalone preview uses
explicit absent values without altering the original item-context descriptor.

Save/reopen, undo/redo and recovery preserve generation descriptors. Preview trees
and local models are independently constructed from authored values. Template
assignment is a no-op for an existing reference; undo/redo references remain
protected against asset deletion.

## Delivery and acceptance

The first implementation includes bounded nonvirtualized generation,
item adapters, XML/prepared/native parity and editor settings. The second adds
vertical virtualization with validated exact extents and the same entry
identity/context, atomicity and cleanup rules.
Horizontal/grid virtualization and heterogeneous template selectors need their
own geometry and selection contracts. Acceptance evidence is recorded separately
from the issue's administrative state.

Write failing tests before each production behavior. Use parameter tables for
capacity/empty-policy combinations and XML fixtures for larger authored trees.

| Context | Required evidence |
| --- | --- |
| Capacity | Source sizes zero, below/equal/above `N`; `N=0`; dynamic overflow; first `N` only. |
| Empty state | Missing record versus empty text; typed absent values; present/empty transitions. |
| Composition | Nested children/local references; independent local models; invalid imports/cycles. |
| Updates | Insert/remove/move/replace/field change; identical writes; several notifications coalesced. |
| Identity | Same key after reinsertion; instance replacement; scoped descendant lookup; no state leakage. |
| Interaction | Focused child retained on reorder; removal fallback; hidden selection; stale reverse writes. |
| Resources | Delayed completion after reuse, failed staging, asset field change and mount replacement. |
| Atomicity | Failure at each observed allocation/admission point; conversion failure; cancellation and retry. |
| Cleanup | Subscriptions, input retirements, pending jobs and leases released after shutdown/failure. |
| Persistence | XML round trip, prepared decode, compiled native construction and editor undo/recovery parity. |
| Geometry | Generated and explicitly authored equivalents in vertical/horizontal stacks and grids, with unequal entry extents. |

Measure Release workloads at 0, 5, 10, 128 and the admitted maximum records,
including nested templates, reorder and complete replacement. Compare against
equivalent authored trees with the same input, layout and paint work. Report
logical/realized/live node counts, subscriptions, leases, PMR live/peak bytes,
global allocation requests and P50/P95/P99 CPU latency from source flush through
generation, capture, layout, paint and input preparation. Separate setup from
steady updates and failed-update cleanup. GPU/storage latency and process memory
require separate measurements. Publish actual results without a speedup claim
based solely on homogeneous mode.

## Direct widget placements

UI XML version 5 supports an explicit widget placement on an Overlay element:

```xml
<ui version="5" kind="ui">
  <element id="root" panel="vertical"/>
  <element id="notice" parent="root" panel="overlay">
    <widget asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/>
  </element>
</ui>
```

The placement owns its local slot, layout, and visual transform. The mounted
source owns its subtree and local models. Each placement receives independent
runtime context and the same catalog revision. A widget placement has no
authored children. Widget definitions cannot contain other widget placements,
and widgets that require a collection item are mounted through entry templates.
Prepared UI version 15 carries the placement references and embeds distinct
widget sources in the same typed dependency table used by generated entries.
