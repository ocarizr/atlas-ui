# MVVM runtime

`atlas::mvvm` provides immutable data-defined schemas, typed observable state,
typed keyed collections with immutable captures, named actions/events, bounded owner dispatch and instance-bound subscriptions.
It depends on diagnostics and result. It has no UI, XML, input or scheduler dependency.

`try_compile` returns a complete immutable schema or a typed validation error.
Invalid definitions and budget failures leave the previous schema intact.

See [ViewModel contracts](../../docs/mvvm.md). Authoring is in
[`mvvm_content`](../mvvm_content/README.md); UI integration is in
[`ui_mvvm`](../ui_mvvm/README.md).
