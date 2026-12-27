# Localization

`atlas::localization` owns reusable string tables and independent language contexts.
It has no UI, editor, filesystem, scheduler or native SDK types in its public API.
Applications obtain XML bytes through the streamer and call `parse_xml`; native
factories can construct the same `definition` and use identical validation.

## Read-only validation

Include `<atlas/localization/validation.hpp>` and link `atlas::catalog_validation`
to check an existing `definition` without XML, ICU, callbacks or publication.
The C++20 validator takes a const reference and a writable span of disposable
`validation_slot` objects. It allocates no storage and never changes the input.
The caller owns the definition and scratch for the duration of the call.
Use separate scratch for overlapping calls.

```cpp
std::array<atlas::localization::validation_slot, 256> scratch{};
const auto checked = atlas::localization::validate_catalog(candidate, scratch);
if (const auto* error = checked.error_if())
{
    // Copy the fixed-size error before checked goes out of scope.
    return report(*error);
}
```

Supply one slot per fallback message, at most 65,536.
An empty span works for an empty schema. For a sizing pass, pass an empty span and retry only on
`catalog_errc::insufficient_space` with `required_slots` entries. Table counts,
tags, direction and fallback existence are checked before the size request.
Scratch contents are unspecified to callers after either outcome.

The fallback is checked first, even when declared last. Only the scratch
index is sorted. Translation tables follow in declaration order, using
binary search for membership and one marker per key to detect duplicates.
The fixed `catalog_error` carries an explicit numeric `catalog_errc`, a
`catalog_operation` and zero-based language, message, form and byte positions.
Unused positions are `catalog_error::absent`. Invalid continuations point to the
offending byte. Truncation and invalid scalars point to the sequence start.
Length errors identify the first excess byte or the end of short input.
Errors have no borrowed strings. Format or translate them at the caller boundary.

The catalog and context APIs now use checked results. Callers must inspect
`value_if()` or `error_if()` before consuming parsed XML, normalized tags,
serialized XML, plural selections, key handles or translated text. XML syntax
and vocabulary failures include the byte offset when the parser supplies one.
Semantic failures carry the same coordinates as `validate_catalog`.

```cpp
auto parsed = atlas::localization::parse_xml(bytes);
if (const auto* error = parsed.error_if())
{
    return report(*error);
}
auto created = atlas::localization::context::create(std::move(*parsed.value_if()));
if (const auto* error = created.error_if())
{
    return report(*error);
}
auto owner = std::move(*created.value_if());
const auto selected = owner->select("pt-BR");
if (const auto* error = selected.error_if())
{
    return report(*error);
}
```

This source change requires rebuilding consumers. Rebuild and
redistribute the matching result, diagnostics and localization products together.
Installed CMake clients load `share/atlas/result.cmake` and `diagnostics.cmake`
before `localization.cmake`. The latter exports both localization targets.

## Shared result contract

The independent `atlas::result` interface target provides `<atlas/result/result.hpp>`.
Construct a `[[nodiscard]] atlas::result<T, E>` with `success(args...)` or
`failure(args...)`. Use `result<void, E>::success()` for completion.
Both payloads can have the same type. Objects must support nonthrowing move
construction and destruction. Each factory requires nonthrowing construction
from the supplied arguments. Callers remain responsible for evaluating arguments
and for any allocation internal to their payload types.

`has_value()` checks the active branch. On an lvalue, `value_if()` for non-void
values and `error_if()` return borrowed pointers, null on the inactive branch.
Move construction keeps the source branch active with its moved-from payload.
Copy and assignment are disabled. The transport owns exactly one alternative
and does not allocate separate storage or impose compiler flags on clients.

## Tables and lookup

```xml
<localization fallback="en">
  <language tag="en" direction="ltr">
    <string key="settings.title">Settings</string>
    <plural key="inventory.items">
      <form category="one">One item</form>
      <form category="other">Items</form>
    </plural>
  </language>
  <language tag="ar" direction="rtl">
    <string key="settings.title">إعدادات</string>
  </language>
</localization>
```

The fallback language defines the complete key schema. Other languages may omit
keys, but cannot introduce unknown ones. Each message contains either one literal
(including empty/whitespace-only text) or cardinal forms with a required `other`.
Forms are `zero`, `one`, `two`, `few`, `many`, `other`. Unsupported/duplicate tags,
keys, forms, nested literal markup, invalid UTF-8 and malformed XML are rejected.
Text remains UTF-8; no Unicode normalization or case folding is performed on keys.

Language tags use a bounded ASCII BCP-47-shaped syntax, normalized to lowercase:
an initial 2–8-letter language followed by hyphen-separated 1–8-character
alphanumeric subtags, at most 63 bytes. This does not implement every grandfathered
BCP-47 spelling or validate language registry membership. No system locale is read
implicitly. Lookup tries the requested tag, progressively shorter parent tags,
then the explicit fallback, independently for each key. Unknown requested languages
therefore use the configured fallback. Resolved text reports the actual translation
locale and direction, rather than incorrectly inheriting those of the request.

`context::key` resolves a name once. A compact context-owned key indexes a
pre-resolved translation map in constant time after selection. Reload must retain
the exact fallback-key schema; declaration order can change. Schema changes require
rebuilding bindings in a new context. Foreign handles and missing keys fail explicitly.

Plural selection requires a finite count. Rules belong to the translation locale;
a missing category uses that message's `other` form. Messages are selected as authored:
count insertion, ICU MessageFormat, arbitrary parameter substitution, decimal display
formatting, dates, collation and ordinal selection are outside this API.

## Publication and lifetime

Create independent contexts for editor chrome, document previews and runtime views.
Select or reload only on the creating thread, at the application's owner phase
boundary. Tables, indices and notification batches are prepared before publication.
Validation failure, refusal of a translation or observer buffer, and cancellation
before publication leave the old revision intact. Global allocation exhaustion
in standard containers or callback storage remains outside this contract.
Selecting the same canonical requested tag is a no-op; a successful reload publishes
a new revision. Retained `resolved_text` owns its strings and survives later changes.

Observers run in registration order after commit. They may resolve/read text and
cancel tokens. Recursive selection, reload and registration are rejected.
A callback must be `noexcept` and return `bool`. Returning false records a
diagnostic and subsequent observers still receive the committed language.
Custom cardinal selectors must be `noexcept` and return `plural_result`. Consumers retain their old output on refresh failure and can retry.
Move-only subscriptions disconnect on destruction; cancelling a captured later token
suppresses its delivery. Context teardown disables all callbacks without invoking them.

Admission: at most 128 languages, 65,536 messages per language, 128 UTF-8 bytes per
key, 16,384 bytes per literal/form, 8 MiB XML/decoded key-and-text bytes, and 1,024
live observers per context. Indexed fallback storage is bounded by the language/key
product. These limits bound individual operations, not total process memory. Native
string/vector/control-block allocations currently use the standard allocator; this
library does not override global allocation. The memory audit remains tracked in #116.

## Platform and diagnostics

Windows Desktop uses the SDK ICU C API (`icu.lib`, Windows 10 1903 or newer) for
cardinal rules. The implementation lives under `libs/platform/windows/localization`
and is selected by `ATLAS_TARGET_PLATFORM` and native integration settings. No new
vcpkg dependency or handwritten English-only language-rule fallback is introduced.
The SDK-free profile supports tables, contexts and injected selectors; default native
plural selection reports unavailable. Literal-only contexts still work in that profile.

ICU/CLDR data and installed fonts are OS-dependent. Results are deterministic for
the same inputs and backend data, not a promise of identical language data across
Windows releases. The current adapter opens/closes a native rules object per plural
resolution; selection is change-driven, not a required per-frame operation. Cache or
batch only after measuring representative repeated-count workloads.

Injected diagnostics cover `localization.parse`, `localization.construct`, `localization.resolve`,
`localization.publish` and `localization.reload`. Failures and observer refusals
log when a destination is configured. Profiling follows the global AUTO/ON/OFF policy.
No worker pool or per-label job is created. A context publishes on the owner; independent
owned resolved text can be passed to later jobs that do not mutate its context.

## UI integration

`ui_text::localized_label::create` subscribes to a pre-resolved key, owns its font family and
retains immutable text/provenance/glyph snapshots. It refreshes only after language,
reload or explicit count changes, shaping with the translation locale and direction.
`set_count` and `refresh` require an explicitly live context. Check the result of
creation, refresh, count changes and metric application. Failed shaping preserves
the previous snapshot even if the context already has a newer revision. A
non-owner snapshot query returns a null pointer.

At the owner boundary call `apply_metrics(tree, element)` before layout. It publishes
natural text dimensions through `element_tree::set_layout`, retaining authored
constraints, margins, identity and hierarchy. Unchanged metrics cause no extra layout
invalidation. Width-dependent wrapping still requires a refresh with an appropriately
configured label width; this API does not automatically mirror the widget tree or
rebuild/upload glyph atlases. Use the existing text paint/upload lifecycle for the
new glyph snapshot. No declarative localization inspector or automatic application-wide
language settings UI is supplied by the library.

## Measurement

`atlas_localization_benchmark` measures warmed owner language swaps plus resolution
of every pre-bound key for 16/1,024 keys, four languages and 32 observers.
It verifies fallback provenance and listener delivery. An untimed sample
reads `context::publication_stats()` before and after a change. The
`publication_calls` and `publication_requested_bytes` fields cover successful
requests for the resolved translation index and captured observer batch.
They exclude returned strings, standard container storage, diagnostics and user
callbacks. Older process-wide C++ allocation timings and counts use a different
measurement contract and should be kept as historical data.

The smoke check validates 1,024 keys using fixed scratch and checks the exact
position of an unknown key in the final translation. It also requires 1,000
unchanged selections to leave revision, listener delivery and publication
buffer requests unchanged. `--smoke` runs fewer samples with no timing
threshold. Timing excludes startup, XML loading, plural-rule selection,
native shaping, GPU work and storage.
