# Accessibility

Independent bounded semantic snapshots and asynchronous assistive action requests.
The library depends on diagnostics, result and the C++20 standard library.
Default channels use fixed budgets. For custom budgets, check the result of
`channel::create` before attaching any native clients. Validation, publication,
draining and shutdown report failures through `channel_result`.

See [contracts and integration](../../docs/accessibility.md).
