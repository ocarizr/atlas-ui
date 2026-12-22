# Job scheduling and cooperative cancellation

The scheduler provides generic scheduling policy to the direct-dispatch API. It does not
introduce UI, storage, codec or application concepts into the jobs library.

## Configure a client, keep one pool

`job_dispatcher::with_options(job_options)` returns another lightweight client of
the same pool. Existing calls still use normal priority and no cancellation token.
Options are copied into each accepted task; changing a client does not modify work
already accepted. An invalid priority is rejected before admission.

```cpp
std::vector<int> values(4096, 21);
atlas::jobs::job_system runtime{4};
std::stop_source stop;
auto jobs = runtime.dispatcher().with_options({
    .priority = atlas::jobs::job_priority::background,
    .cancellation = stop.get_token(),
});
auto work = jobs.parallel_for(
    "transform", std::span{values}, 128,
    [](atlas::jobs::job_context& context, std::span<int>& range)
    {
        for (auto& value : range)
        {
            context.throw_if_cancelled();
            value *= 2;
        }
    });

// Any owner of this standard C++ stop_source can request the batch to stop.
stop.request_stop();
try
{
    work.wait();
}
catch (const atlas::jobs::job_error&)
{
    // Inspect work.exception(): cancellation is job_cancelled; other errors remain errors.
}
runtime.shutdown();
```

One token can group multiple independent jobs, clients or pools. Destroying a
source does not request cancellation; tokens retain its stop state. The scheduler
does not register synchronous stop callbacks or execute user cleanup from
`request_stop()`.

## Worker and coordinator notifications

Workers wait for shared-ready work or callbacks bound to their own worker.
Coordinators register a stack-owned condition in the task they await. Pool
idle/drain waits use a separate shared condition. Queue publication, intrusive
registration, waiter counts and predicates share the scheduler mutex.

For each group of newly published shared-ready entries, the scheduler issues
`min(new_entries, waiting_workers)` calls to `notify_one`. Waiting workers include
notified workers that have not yet reacquired the mutex; this count does not
measure OS parking. A worker already running finds queued work on its next
selection. Successors released by one task completion, legacy graph successors
and legacy graph roots each form one notification group. Built-in ranges also
publish prepared ready children in groups of at most eight; individual child
charges and partial-admission semantics remain defined by the admission contract.

Worker-affine callback publication broadcasts on the worker condition when workers
are waiting, since only the origin worker can deliver the callback. Caller-affine
publication signals its origin's registered task wait, or the drain condition
when that origin is waiting for idle. Direct-task terminal publication signals
each waiter on that task with `notify_one`; it does not scan unrelated tasks or
producers. A child becoming terminal cannot by itself satisfy its unfinished
parent's wait. A coordinator unregisters before pumping its mailbox and checks
the terminal predicate again before registering. This prevents lost wakeups
without retaining stale waiter pointers. Pending waits retain the task state
across callbacks that reset the original handle wrapper. Completed waits retain
their lock-free result path.

Legacy completion, observer delivery and bounded-record cleanup broadcast to
registered drain waits only when the idle predicate becomes true. Mailbox
publication also wakes a drain waiter when its origin must pump callbacks before
the pool can become idle. Ordinary task wait conditions allocate no auxiliary
heap storage; opt-in scheduler profiling uses a measured condition adapter so
mutex reacquisition remains included in its lock histograms. Workers with ready
work bypass stop-token wait registration and select the next ready entry directly.
These progress events do not wake workers unless they also publish eligible work.

Explicit signal counts and worker eligibility checks are available through
[scheduler profiling](job_profiling.md#scheduler-attribution). They do not count
threads awakened by the OS. See the [wakeup measurements](job_wakeup_measurements.md)
for measured costs, regressions and acceptance limits.
The [consumer completion-wait comparison](job_completion_measurements.md) records
the earlier sticky-wait-flag implementation. The
[final revision report](job_scheduler_revision_measurements.md) measures the
current targeted waits and records their gains, limitations and acceptance.

## Priorities and fairness

The pool has three FIFO ready queues: `high`, `normal`, and `background`. A weighted
credit round grants 4, 2 and 1 dispatches respectively. Selection prefers the
highest ready class with remaining credit. When no nonempty class has credit,
credits reset; empty queues never idle a worker. Prepared list nodes move between
queues without allocation under the scheduler mutex.

FIFO means ready-publication order within a class. A dependency-bound job becomes
eligible only when all prerequisites are terminal. Running callbacks are never
preempted, and priorities do not modify OS thread priority or worker count. The
legacy `submit` and sealed-graph APIs use the normal queue and retain their existing
callback/error contracts; configurable policy belongs to direct dispatch.

A continuously nonempty ready class receives service within at most 13 successful
dequeues, including the next service. This conservative bound covers previously
spent credit and new arrivals: at most one residual round plus the higher-priority
part of the next round can precede it. With all three queues continuously supplied,
each full round contains 4/2/1 dispatches. This bounds service for a class's head;
older FIFO entries still precede later jobs in that class.

These are dispatch-count bounds, not real-time deadlines, CPU-time shares or finish
order guarantees. A long/nonreturning callback can occupy a worker regardless of
priority. Split CPU work into finite chunks; keep blocking I/O off these workers.
Ready background dependencies still receive service when high-priority dependents
and other high-priority roots coexist. There is no priority donation or affinity.

Admission remains unlimited by default. The optional shared
[record budget](job_admission.md) applies equally to all priorities; background
backlog can exhaust capacity before a higher-priority request arrives. Cancellation
does not turn admission into a drop policy: even pre-cancelled requests require
capacity and produce observable completion handles when admitted.

## Scope and cancellation outcomes

| Operation | Priority/token policy | Completion ownership |
| --- | --- | --- |
| Configured dispatcher `run`, `after`, `fence`, `parallel_for` | Copy client options | Independent root |
| Context `spawn`, `after`, `parallel_for` | Inherit originating task options | Child joined by its parent |
| Context `continue_with` | Inherit originating task options | Independent successor of parent completion |
| Context `dispatcher().run` | Default normal/no token unless explicitly configured | Independent root |

Cancellation of a source affects tasks carrying its token, not unrelated jobs just
because their submission happened inside another callback. Ordinary sequencing
also does not implicitly share a cancellation token.

- If the token is requested when a worker selects an otherwise runnable task, its
  callback is suppressed and its status becomes `cancelled` after cleanup.
- A running callback checks `context.stop_requested()` or calls
  `context.throw_if_cancelled()`. Throwing `job_cancelled` records cancellation;
  returning normally commits callback success even if a request raced with completion.
  A parent still joins and aggregates its children's outcomes.
  A callback can also explicitly throw `job_cancelled` when its own work is obsolete.
- Built-in range admission checks cancellation between chunk submissions; chunks
  inherit the token and are checked again at dispatch. Application callbacks choose
  checkpoints inside a chunk.
- Existing children always join before parent input/scratch release and completion,
  including cancellation and failure. Throwing `job_cancelled` propagates a completion
  outcome; it does not request the shared token or cancel unrelated siblings.
  Cancellation is not rollback: writes and
  external side effects already performed remain visible.
- Pending tasks still wait for prerequisites to become terminal before cleanup.
  Cancelled prerequisites suppress dependent callbacks as `skipped`, preserving the
  cause. Cancelling a token does not detach dependency edges or release borrowed data
  early. A failed prerequisite takes precedence over a task's pre-dispatch request.
- Non-cancellation failures outrank cancellation when joining children or selecting
  prerequisite errors. Within each kind, registration order remains deterministic.
  A real parent callback failure outranks inherited failures. Sanitizer ownership
  violations are real failures even if the callback cancelled.
- `wait_result()` returns the selected [typed outcome](../libs/jobs/README.md#explicit-outcomes).
  `wait()` preserves the existing `job_error` wrapper and source name.
  Legacy cancellation retains the original `job_cancelled` exception. An explicit
  cancellation has a numeric cause and no exception. Completed
  handles remain observable after pool destruction; late requests never rewrite
  terminal outcomes. No recovery callback is implicitly run after a failed or
  cancelled prerequisite.

Context policy/cancellation methods require the originating callback on its worker,
just like child creation and scratch access. Worker-side waits remain forbidden.
Default shutdown still drains. Request owned stop sources before `shutdown()` to
drain cancelled work; active contexts may admit children during draining, and those
children inherit their parent's token. Shutdown does not force termination of
callbacks, cancel external I/O or request caller-owned stop sources automatically.

## Diagnostics and evidence

`task_handle::priority()` exposes the immutable class. Bounded task traces include
priority and a pool-local `dispatch_index`, in addition to cancellation/skipped
outcomes. Indices also count legacy dispatches, so gaps in incremental traces are
expected. The benchmark XML exports both fields as additive schema-1 attributes.
Suppressed callbacks have zero execution duration in `task_timing`; trace intervals
still delimit dispatch and bookkeeping. Timestamps and dispatch indices are
diagnostics, not replay inputs or stable ordering of independent effects. For
repeatable cancellation outcomes, publish requests at controlled application
boundaries; concurrent request timing can change which callbacks/checkpoints run.

`job_statistics` adds `cancelled`, `queued_by_priority` and
`dispatched_by_priority`, with array order high/normal/background. Queued counts
exclude pending dependencies and joining parents. Dispatch counts include legacy, ready graph and direct entries. A direct entry
whose callback is suppressed still consumes a dispatch; graph nodes skipped without
reaching a ready queue do not. `completed`
includes succeeded, failed, cancelled and skipped outcomes; `failed` excludes
cancelled outcomes. Rebuild consumers with matching headers and static libraries.

Controlled tests exercise all three queues with 192 direct tasks and 1/2/4 workers,
plus legacy jobs occupying the workers before publication. Trace assertions verify
exactly-once completion, per-class dispatch totals and service gaps: at most 13 for
the initial residual round and 7 thereafter for this fixed cohort. A late-arrival
case exercises the 13-dispatch worst case; a separate 128-entry background backlog
checks urgent admission. Tests also cover pending/running cancellation, ranges,
unrelated roots, continuation suppression, joins, error precedence, cleanup,
shutdown and completed-handle lifetimes. Tests use controlled gates rather than
wall-time performance thresholds. Windows ASan/static analysis and repeated runs
supplement these invariants; native Windows TSan remains unavailable.

The scheduler has no work stealing, priority donation, deadlines or automatic
grain tuning. Optional admission limits bound records as described in the
[admission guide](job_admission.md); they do not reserve capacity for urgent work.
Consumer-specific QoS budgets are not established
by these service bounds; follow-up work is tracked in
[Jobs](https://github.com/ocarizr/atlas-ui/issues/24).

Completion notifications add separate affinity queues and delivery counters; the
[callback contract](job_callbacks.md) explains their interaction with
these general-work service bounds and the origin-thread lifecycle.
