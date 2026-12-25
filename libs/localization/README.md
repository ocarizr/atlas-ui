# Localization

Reusable XML string tables, per-context language selection and cardinal plurals.
The portable public API separates owner publication from native plural data.

Use `context::create` and inspect the result of every lookup or publication.
Callbacks report failure through a nonthrowing boolean return. A failed callback
does not undo an already published language or prevent subsequent notifications.

See [the contract](../../docs/localization.md) and the public headers under
`include/atlas/localization`. Acquire bytes through the streamer; this library
never reads application files directly.
