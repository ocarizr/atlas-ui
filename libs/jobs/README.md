# Atlas Jobs

## Migrating to version 2

Rebuild dispatchers and observers together. Completion events expose
`failure` with the scheduler code, detail and source identity. The observer
does not receive a retained exception. Graph and direct handles now expose
`failure_name` and typed results in place of `exception()`. Graph statuses
are optional for unknown IDs. Check the result of each `precedes` operation
and use `pool.wait_result(graph)` for graph completion.

A null callback, an invalid completion filter or an invalid range policy
returns a rejected handle before the scheduler reserves storage. Inspect
`outcome()` immediately or use `wait_result()` on the coordinator. The
corresponding codes are `invalid_callback`, `invalid_event` and `invalid_range`.
These rejections have zero origin and no scheduled work. A default handle
continues to report `invalid_handle`. Unadmitted direct handles have no
status or priority. They report empty labels and a zero ID. Timing and scratch
statistics are optional until a task is complete.

The scheduler and its tests compile with exceptions disabled. Return
`job_result` from fallible callbacks and inspect `admission()` before relying
on work being scheduled. Use `wait_result()` on a coordinator to observe
completion, including errors reported by joined children.

## Execution

Check `pool.initialization()` when worker count, scratch settings or sanitizer
policy come from configuration. A zero worker count (`invalid_worker_count`),
a zero or non-power-of-two cache line (`invalid_sanitizer`), or a missing
scratch upstream or zero block size or budget (`invalid_scratch`) leaves the
pool closed. No workers start and no job, graph or notification can reserve
storage. Checked submission, drain and shutdown report the configuration
failure. Statistics remain readable.

Adapters that admit borrowed work and then wait for it can call
`jobs::is_coordinator_thread()` from `<atlas/jobs/execution.hpp>` **before**
admission. Reject a false result on workers, executing callbacks and terminal observers,
preventing an invalid wait from leaving accepted work using released input storage.
This is a generic preflight check; existing wait APIs retain their own validation.

A reusable C++20 CPU-job library with persistent workers, dependency handles,
scoped children, parallel ranges and an optional declared-access sanitizer.
Ranges accept an [explicit execution policy](../../docs/job_range_policy.md)
for per-chunk jobs or serial bounded callbacks inside one scheduled scope.
Composition roots may set `job_system_options::max_admission_records`.
Check `handle.admission()` after `submit`, `submit_graph`, `try_run`, `try_after`,
`try_fence`, `try_spawn` or `try_parallel_for` to observe `capacity_exceeded`
or `stopped` before waiting. Return a refused child's admission result from
the parent callback when its work depends on that child.
Direct operations use the same handle contract.
Completed handles retain capacity until their result/metadata storage is released.
The [admission guide](../../docs/job_admission.md) defines units and partial fan-out.
Windows x64 is currently validated. Public APIs and scheduling code are platform
agnostic; there are no Windows SDK, UI, ECS, codec or application dependencies.

Direct tasks share one completion state for status, result and waits. Completed
handle waits avoid the scheduler mutex; pending waits still cooperate with the
caller's notification queue. See the [workload guide](../../docs/job_workloads.md)
for allocation/timing methodology and measurement limits.
Task/link metadata still uses ordinary allocation and the scheduler's shared
mutex. The [allocation evaluation](../../docs/job_allocation_measurements.md)
records the rejected bounded-cache experiment; it did not introduce a production
pool or change scoped scratch ownership.
The [range dispatch experiment](../../docs/job_range_study.md) compares benchmark-only
runner assignments with the supported `parallel_for`; its
[measurements](../../docs/job_range_measurements.md) do not select a production policy.
Ordinary tasks retain scalar origin/creator identities for late registration;
delivery metadata is allocated only for separate notification tasks. Empty and
single-predecessor submissions bypass the generic dependency index. See the
[storage contract and probe](../../docs/job_task_storage.md) and its
[measurements](../../docs/job_task_storage_measurements.md).
Sentinel-free dependency/ready links, inline capacity ownership and bounded
ready-range publication reduce metadata and commit-lock traffic while preserving
individual chunks. See the [revision measurements](../../docs/job_scheduler_revision_measurements.md).
That report records completion of #34, #35, #39, #42, #43 and #46 under the
accepted scope, including measured gains, chain regressions and unmet consumer
speedup targets. Further optimization is separate work.
Small trivial payloads use direct callable storage and active-context checks
avoid redundant shared ownership; see [orchestration costs](../../docs/job_orchestration.md).

The [follow-up backlog](https://github.com/ocarizr/atlas-ui/issues/24) records outstanding
production contracts, safety/observability limits and deferred optimization gates.

The public API supports an optional `job_system_options::observer` for terminal direct-task
events outside scheduler locks. `wait_idle()` and `shutdown()` drain these deliveries;
source handles may become observable before delivery finishes. Observer callbacks
are noexcept and cannot wait, reuse saved contexts or perform external I/O. The
[diagnostics adapter](../jobs_diagnostics/README.md) integrates logging and Chrome
traces without adding a logging dependency to jobs. Rebuild matching clients after this layout change.

## Three explicit dispatch relationships

The application creates one `job_system` and injects copyable `job_dispatcher`
views into consumers. A dispatcher does not create workers. Inside a callback:

```cpp
jobs.run("discover", [](atlas::jobs::job_context& context)
{
    if (const auto roots = context.dispatcher())
    {
        roots->run("independent", [](atlas::jobs::job_context&) {});
    }
    context.spawn("child", [](atlas::jobs::job_context&) {});
    context.continue_with("after discover", [](atlas::jobs::job_context&) {});
});
```

- `dispatcher()->run`: an independent root; the current job does not join it or
  inherit its failures. Keep its own handle when its result matters.
- `spawn`: an attached child, admitted from the executing parent's callback.
  The parent joins all descendants and retains its input until they finish.
- `continue_with`: a separate root depending on completion of the current job,
  including descendants and input cleanup. It is not joined by that current job.
  If the current job fails, the continuation is skipped.

Context validation compares the currently executing body with its original
scope. Outside that body, `dispatcher()` and `priority()` are empty,
`try_scratch()` returns null and `cancellation()` reports `wrong_thread`.
Within it, `cancellation()` reports `cancelled` only when the task's token
has received a stop request. Propagate that result at cooperative checkpoints.
Use `try_dispatch_callbacks()` to validate coordinator affinity before pumping.

Only attached children inherit the parent's input lifetime. Independent roots
and continuations must own their data or share storage with sufficient lifetime.
A continuation starts after the prior input has been released: a raw pointer or
span into that input would already dangle. Guards do not repair such ownership.

`context.after(handle, ...)` creates a child with an additional prerequisite;
`dispatcher.after(handle, ...)` creates a separate dependent root. A child cannot
wait for its own parent's completion: that would form a cycle. Context methods
require the originating callback on its executing thread. A saved dispatcher may
be used by other producers while the runtime is alive; a saved context is not a
cross-thread scheduling client. Shutdown rejects new roots, including independent
jobs and continuations, while accepted callback contexts may still spawn children.

## Safety layers

| Layer | Contract |
| --- | --- |
| Compilation, always | Direct callbacks are stateless and take explicit input. They return void or a nonthrowing `job_result`. `write_access` rejects const spans. Access guards cannot be copied. Discarding a guard produces a nodiscard diagnostic. |
| Runtime, always | Validate handles, runtime ownership, cycles, contexts, names and functions. Reject worker waits/shutdown. Own task inputs and join children before releasing them. Validate declared region descriptors. |
| Job sanitizer | Check simultaneously live declared access scopes; reject overlapping read/write or write/write scopes across jobs. Allow read/read scopes. Retire and report guards escaping the callback. Warn about disjoint scopes sharing an assumed cache line. |
| Compiler tools | Use ASan for instrumented memory errors and static analysis for additional findings. These are separate from the job sanitizer. |

The job sanitizer is enabled when building the library, not by an IDE or a source
scan. CMake's public usage requirements propagate its configuration through every
link to `atlas::jobs`, including imported packages and transitive consumers.
Instrumentation runs on exercised jobs during tests/application execution; it does
not run user workloads at compilation time. Normal C++ constraints are compile-time
checks. Existing independent `submit` and sealed graph callbacks keep their earlier
contracts and have no injected context for declared memory scopes.

## Declare accesses before touching shared memory

```cpp
auto done = jobs.run("update", std::span<int>{values},
    [](atlas::jobs::job_context& context, std::span<int>& data) noexcept
    {
        auto access = context.try_access(atlas::jobs::write_access(data));
        if (const auto* error = access.error_if())
        {
            return atlas::jobs::job_result::failure(*error);
        }
        for (auto& value : data) { ++value; }
        return atlas::jobs::job_result::success();
    });
const auto outcome = done.wait_result();
```

`read_access(span)` permits const or mutable spans. `write_access(span)` requires
mutable elements. `context.try_access({read_access(a), write_access(b)})` registers a
batch of scopes atomically with respect to other access registrations. Keep the
move-only guard until the last access, and destroy it inside the callback. Guard
moves transfer registration and RAII releases scoped guards on return.
An empty span is valid. A guard borrows memory; it does not own or pin storage.

`parallel_for` automatically declares each chunk for the duration of its callback:
const element spans are reads, mutable element spans are conservatively writes.
Use const spans for read-only ranges. Arbitrary payload pointers and globals need
explicit declarations; their targets cannot be inferred from the C++ type.

Use `context.try_access(...)` before touching the declared regions. Return the
reported failure when the request contains an invalid region (`invalid_access`)
or conflicts with another active declaration (`conflicting_access`). Keep
the successful result alive for the entire access period. Built-in range
callbacks use this same check.
An escaped guard is invalidated at callback return and fails an otherwise successful
job. If the body already failed, preserve that original failure and still report
the misuse. The checker does not silently serialize conflicting jobs or add edges.

`runtime.sanitizer_report()` returns enabled status and bounded diagnostics with
job names, kind and severity. Conflicts and escaped guards are errors. Possible
false sharing is a warning; it does not fail or delay a job. Review warnings in
integration tests/profiling; they are collected, not printed automatically.
`job_sanitizer_options` configures the assumed cache-line size (default 64 bytes,
a positive power of two) and diagnostic limit (default 128). Extra events increase
`dropped`; reaching the limit does not disable conflict rejection. In validation,
assert that unexpected errors and dropped diagnostics are absent.

These are conservative checks of **declared scopes in one runtime on exercised
paths**, not instrumentation of every C++ load/store. They cannot prove arbitrary
race freedom, ownership, pointer lifetime, determinism or performance. Guards that
are too short, missing declarations, aliasing beyond a span, multiple pools and
unexecuted paths leave gaps. Atomic accesses/external locks are not modeled;
place declarations inside an actual lock's scope or use an appropriate analysis.
False-sharing warnings are cache-line heuristics, not hardware contention samples.
Do not use their absence as proof or insert padding without measurement.

## Scoped scratch memory

`context.try_scratch()` borrows a lazily created, thread-safe monotonic allocator
for the duration of the task and its joined children. An expired context returns
null. Invalid alignment, reservation overflow and budget exhaustion leave
statistics unchanged and return null from `try_allocate`.

```cpp
auto* scratch = context.try_scratch();
auto* buffer = scratch ? scratch->try_allocate(256 * sizeof(int), alignof(int)) : nullptr;
if (!buffer)
{
    return job_result::failure(job_failure{job_errc::storage_exhausted});
}
std::uninitialized_fill_n(static_cast<int*>(buffer), 256, 0);
```

Children may borrow parent-owned buffers and the parent allocator. Their own
`context.try_scratch()` provides a separate scope. Independent roots and
continuations do not inherit this lifetime. Explicitly destroy nontrivial
objects before the join completes. All storage is reclaimed together before
completion is published, even if a handle remains alive.

`job_system_options.scratch` configures block size, per-task reserved-byte budget
and upstream resource. Defaults are 4 KiB blocks and a 4 MiB budget per used task.
The budget accounts for reserved block storage. The default path uses checked
aligned allocation. A custom upstream resource must outlive all borrowing work
and support concurrent requests across tasks. Its own storage must be provisioned
for the configured block budgets.
`handle.scratch_usage()` becomes available after completion and reports successful
allocation calls, requested bytes, block count and the scope's reserved high-water
mark. Memory is already released when these terminal statistics are read.

## Bounded task tracing

Use `job_system_options` at the composition root when collecting a trace:

```cpp
atlas::jobs::job_system_options options;
options.worker_count = 4;
options.trace_capacity = 4096;
atlas::jobs::job_system runtime{options};
auto done = runtime.dispatcher().run(atlas::jobs::job_label{"transform", "processing"},
    [](atlas::jobs::job_context&) {});
const auto outcome = done.wait_result();
auto report = runtime.trace_report();
```

Existing string names remain valid. Categories are diagnostic tags; they do not
set priority. Children inherit an empty category from their parent, including
parallel chunks. Independent roots/continuations can receive explicit labels.
Handles expose runtime-local IDs and category views, retained as long as the handle.

Tracing is disabled by default. When enabled, the runtime keeps at most the first
`trace_capacity` admitted incremental tasks. Records include IDs, parent joins,
prerequisite IDs, worker index, terminal outcome, scratch usage and submission,
readiness, callback-start/end and completion timestamps relative to runtime creation.
`pending` counts admitted records not completed yet; `dropped` exposes capacity
exhaustion. A bounded snapshot is not a complete trace when either is nonzero.
Task records contain no callbacks, borrowed buffers or exception objects.

Collection is opt-in and changes scheduling/allocation overhead. Take snapshots
after a batch where practical; copying live reports holds the scheduler lock.
This incremental-task recorder excludes independent jobs and sealed graphs. The repository's benchmark
exports its own XML trace and reports callback occupancy, not OS CPU utilization.
Scheduling order and timestamp values are observations, not deterministic outputs.
Skipped records describe dispatch/cleanup intervals; their callbacks did not run.
Rebuild consumers with the matching exported headers/library. String-name call
sites remain valid, but mixing previously compiled interfaces is not supported.

See [causal profiling and instrumentation cost](../../docs/job_profiling.md) for
combined runtime snapshots and opt-in scheduler lock/stage distributions.
Task timing remains available with those diagnostics disabled.

Worker readiness and coordinator completion/drain waits use separate conditions.
Direct-task terminal publication signals only that task's registered coordinators.
Stack-owned wait registrations also let mailbox publication address its origin.
Idle waits retain a separate shared condition. Pending waits retain task ownership
across pumped callbacks that reset the handle; completed waits need no extra owner.
Observer retirement and bounded-record retirement signal satisfied drain predicates.
Shared-ready publication limits notification calls to new entries and waiting workers;
worker-affine callbacks retain broadcasts to reach their origin. See the
[notification contract](../../docs/job_scheduling.md#worker-and-coordinator-notifications)
for waiter accounting and delivery rules.

## Explicit outcomes

Include `<atlas/jobs/job_result.hpp>` for `job_result`, an
`atlas::result<void, job_failure>`. Direct work, chunks, notifications, graph
nodes and independent submissions accept either a legacy void callback or a
`noexcept` callback returning exactly `job_result`. The scheduler checks the
signature before type erasure. Avoid converting a result callback to
`std::function<void(...)>` yourself, as that discards its return value.

```cpp
auto task = jobs.run("validate", 17U, [](atlas::jobs::job_context&, unsigned& value) noexcept {
    using namespace atlas::jobs;
    if (value > 10U)
    {
        return job_result::failure(job_failure{job_errc::callback_failed, value});
    }
    return job_result::success();
});
auto result = task.wait_result(); // Coordinator only.
if (const auto* failure = result.error_if())
{
    // Consume failure->code, failure->detail and failure->origin here.
}
```

Checked admission validates dependencies and reserves records before publication.
After admission, `task.outcome()` and `graph.outcome(node)` poll without waiting
for completion. Empty or foreign handles report `invalid_handle`, and unfinished
work reports `not_ready`. Use `ready()` or `status()` to check readiness separately.
Use `task.wait_result()` or `pool.wait_result(handle)` for independent and graph
handles on a coordinator. Checked waits on workers and callbacks return `wrong_thread` immediately.
`try_wait_idle()` and `try_shutdown()` apply the same precondition before
draining work or closing admission.

A direct task progresses from pending to ready, then executes or suppresses its
body and joins all accepted children. Payload and scratch cleanup precede
terminal publication. Observers and origin-thread listeners run after publication.
Repeated observations copy the same numeric result. A listener owns its failure,
even when it returns a failure read from its source.

The scheduler sets the origin on callback exit. Direct jobs use their runtime
ID, independent submissions use their admission sequence and graph jobs use
the builder's one-based `job_id::id()`. Suppressed dependents retain the blocking
origin. A real failure outranks cancellation, including an escaped access guard.
Within one class the parent body wins, then children or prerequisites in
registration order. Graphs select the earliest declared failing source across
all incoming paths, independent of worker order. Chunked ranges join the admitted
prefix. Serial ranges stop at the first refusal. Neither rolls back prior writes.

Direct `wait()` still reports `job_error` with a name and a bounded
`failure()`. Use `wait_for_callback()` only when a legacy caller needs to
propagate the original payload after joining. Use `pool.wait_result(job)` to
join an independent callback and `job.outcome()` to poll. Both observe the
same typed result after the callback input has been released. Explicit result callbacks must only
invoke operations that cannot unwind. Preparing submissions and allocating
scratch storage can still allocate.

## Build, install and reuse

Version 1.1 adds `is_coordinator_thread()` and `nonblocking_scope` in
`<atlas/jobs/execution.hpp>`. Use the scope when invoking an inline notification
that must obey worker wait restrictions even on an idle coordinator. Nested
scopes restore the previous permission when they return. The streamer uses this
guard for ticket notifications and checks the same permission before startup I/O.

Keep `libs/result` beside `libs/jobs` when building from source. A standalone
installation exports both libraries. Version 1.0 changes callback types, handles
and event layouts. Rebuild all consumers and the diagnostics adapter together
and discard cached 0.2 products. The application version is independent.

```powershell
cmake -S libs/jobs -B build/jobs -G "Ninja Multi-Config" -DATLAS_JOB_SANITIZER=ON
cmake --build build/jobs --config Debug
cmake --install build/jobs --config Debug --prefix build/jobs-install
```

In the consuming project's CMake:

```cmake
find_package(atlas_jobs 2.0.0 CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE atlas::jobs)
```

Set `CMAKE_PREFIX_PATH` to the installed prefix. C++20, the toolchain Threads target
and the checker definition propagate through `atlas::jobs`. Configure/build the
matching library variants before installing Debug and Release into one prefix.
The same install/export works from the complete Atlas project. The package includes
this guide, public headers, the compiled library and CMake metadata.

`ATLAS_JOB_SANITIZER=AUTO` (default) enables access tracking in Debug only. `ON`
enables it for every configuration; `OFF` disables tracking. Rebuild the library
to change this; overriding its exported macro in a consumer is unsupported.
Release/AUTO and OFF keep contract/descriptor checks but skip active-access tracking
and its per-access allocations. Sanitized measurements include checker locking and
allocation overhead: use OFF when measuring scheduler performance.

Run the complete repository's jobs tests under Debug, Release, ASan and static
analysis. Native Windows ThreadSanitizer is currently unavailable; ASan and the
job checker do not replace it. See the upstream [LLVM sanitizer documentation](https://clang.llvm.org/docs/AddressSanitizer.html)
and [ThreadSanitizer platform list](https://clang.llvm.org/docs/ThreadSanitizer.html).

## Priorities and cooperative cancellation

Configure a client with `dispatcher.with_options(job_options)` to select
`job_priority::high`, `normal` or `background` and an optional `std::stop_token`.
One weighted 4/2/1 ready-queue policy serves the application-owned pool; default
clients and legacy graphs retain normal priority. Children inherit their parent's
policy. `context.dispatcher()` returns a default client while active. Explicitly
configure it to share a token or priority with other roots.

A requested token suppresses callbacks selected afterward. Running callbacks use
`context.stop_requested()` and return `context.cancellation()`. Normal return commits
success. Cancelled children join before parent payload/scratch cleanup. Dependents
are skipped with the original cause. Real failures outrank cancellation. Handles
expose `job_status::cancelled`. Suppression and explicit cancellation report `job_errc::cancelled`.
Cancellation never rolls back writes or forcibly terminates
threads. Request owned stop sources before shutdown when desired; shutdown drains.

Traces include priority and dispatch order; statistics expose cancelled outcomes
and per-class queued/dispatched counts. See the complete [policy, fairness bounds,
examples and lifetime contract](../../docs/job_scheduling.md).
Rebuild consumers with matching headers and libraries.

## Completion listeners

Use `jobs.callbacks()` or `context.callbacks()` to register `on_complete`,
`on_success`, `on_failure`, `on_cancelled` and `on_skipped` for a direct task handle,
including ranges and fences. Each registration returns a notification handle.
Callbacks receive a scoped context, the immutable completed source handle, and
optional explicit data; capture-free functions follow the same input policy as jobs.

Use `admission()` to observe registration errors, including invalid sources,
wrong-thread registration, saturated admission and shutdown. An owner that
exits before delivery produces a terminal `delivery_failed` outcome. The
notification name and origin remain observable without a synthetic exception.

Register on the source's submitting thread and, for scoped children, inside their
submitting job. Independent-root listeners remain independent, including listeners
for `continue_with`; they do not extend the creating job's input lifetime.
Coordinator notifications run through `dispatch_callbacks(limit)`
or cooperative coordinator waits/draining. Child notifications run on the parent's
worker after its body returns, keep the parent's scope alive and join descendants.
`on_complete` observes every terminal result. Specific filters do not run on other
results; their notification handles complete successfully without invoking the function.
Observer errors remain in their own handles and do not overwrite the source.
Cancellation does not suppress delivery. Callbacks must not reenter waits/shutdown.

See [the full callback contract and examples](../../docs/job_callbacks.md)
for pumping, affinity, owner-thread exit, payload lifetimes and trace/statistics changes.

```cpp
auto delivered = jobs.callbacks().on_complete(
    source, "observe", [](atlas::jobs::job_context&, const atlas::jobs::task_handle& result) noexcept
    {
        // This observer explicitly forwards source errors through its own handle.
        return result.outcome();
    });
const auto outcome = delivered.wait_result(); // Coordinator only; pumps its mailbox until this notification joins.
```

Keep borrowed coordinator data alive through delivery. Child listeners may borrow
owned parent input, but not a returned function's stack. If the owner thread exits,
undelivered notifications fail instead of running the function on another thread.
