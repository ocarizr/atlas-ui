# Input

`atlas::input` provides portable device events, bounded owner ingress, semantic
actions, priority contexts, runtime bindings, modifiers and hold/tap interactions.
It links diagnostics and has no UI, window, renderer or jobs dependency.
The action mapper returns `input_status` from configuration, dispatch and reset.
Listeners return the same status without unwinding. Callers supplying storage
provide a writable span sized by `input_system::storage_bytes`. Rebuild consumers
for the new listener, processor and storage contracts.

See [input contracts and examples](../../docs/input.md). Windows normalization is
private platform code; SDK-free builds retain the action mapper and replay tests.
Physical gamepad support is a future adapter, not a current supported device.


Committed `text_input` packets carry one Unicode scalar in `event::control`. They are raw text,
not held controls or action bindings. The Windows adapter combines UTF-16 `WM_CHAR` surrogate
pairs and discards incomplete pairs on focus loss. During IME composition the system
handles candidate confirmation. `text_entry` provides bounded single-line and multiline
UTF-8 drafts with scalar-safe backspace. Check `text_entry::begin` for `text_status::ok`
before focusing a new draft. Consumers own confirmation, cancellation and focus.
The [Text Box](../../docs/ui_text.md) uses this draft and the reusable Unicode clipboard transport.
