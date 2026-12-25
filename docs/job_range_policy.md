# Explicit range execution policy

`job_dispatcher::parallel_for` and `job_context::parallel_for` accept a
`range_policy{grain, execution}`. Grain is a positive **maximum callback span
size** in both modes; it is never enlarged to avoid scheduling overhead.
The existing grain overload and a policy containing only a grain select
`range_execution::chunks`, preserving existing behavior. There is no default
grain, automatic selection, online calibration or hidden worker-count tuning.
Zero grain, an unknown execution enum and a null callback are rejected before
admission, including for empty input.

```cpp
auto joined = jobs.parallel_for(
    "small map", values, atlas::jobs::range_policy{
        32, atlas::jobs::range_execution::single_task},
    [](atlas::jobs::job_context&, std::span<item> chunk)
    {
        for (auto& value : chunk)
        {
            value.update();
        }
    });
const auto outcome = joined.wait_result(); // Coordinator only; input stays alive through this join.
```

## Assignment and scheduling

| Behavior | `chunks` | `single_task` |
| --- | --- | --- |
| Empty input | Admit a scope, invoke no callbacks | Same |
| Nonempty input at or below grain | Invoke one callback in the scheduled scope | Same |
| Larger input | Admit a child per logical chunk | Invoke bounded chunks in ascending input order inside the scheduled scope |
| Tasks, excluding callback-created descendants | One scope plus one child per chunk for larger input | One scope |
| Maximum callback span | Grain, with a shorter final chunk | Same |
| Parallelism within this range | Eligible children may run concurrently | Callbacks run serially on the scope's worker |

Dispatcher submission admits an independent root; context submission attaches
a new scope to the executing parent. Both remain asynchronous: neither invokes
the callback inside the submitting API call. Even a small attached range
executes in its own scheduled scope. No caller-execution API is introduced.

Priority, cancellation and worker-context rules follow ordinary roots/children.
Attached scopes inherit parent options. Running bodies are not preempted:
`single_task` can occupy a worker for the entire range. Cancellation checkpoints
do not yield the worker to urgent work. Account for this when selecting policy.

Ready chunk publication stages at most eight children on the worker stack and
commits each prepared prefix under one scheduler lock. Preparation/allocations
and rejected payload cleanup remain outside that lock. Every logical chunk keeps
its own task identity, indexed name, priority, access guard, trace and join; this
is publication grouping, not a runner that claims multiple logical chunks.

## Failure, lifetime and observation

Both modes check cancellation at scope entry. Multi-chunk loops check before
each callback or chunk preparation, and again while preparing a ready publication
group; children also use ordinary task-entry
cancellation. Callbacks remain responsible for checkpoints inside long chunks.
A pre-cancelled scope invokes no callbacks. Writes already performed survive
failure or cancellation.

In `chunks`, a callback failure fails its chunk and the scope joins accepted siblings;
existing deterministic error selection and indexed chunk labels apply.
In `single_task`, the first failed callback stops the loop, suppressing later
chunks. Failure belongs to the scope label, with the original cause available
through its handle. Logical chunks have no individual outcomes.

Check `try_parallel_for(...).admission()` for `capacity_exceeded` before
observing any worker result. Rejected work never runs.
The checked `context.try_parallel_for` reports refusal to the submitting parent.
In `chunks`,
later child admission may fail inside a publication group; its prepared prefix
is committed before propagating the failure. Earlier buffered children also
publish if a later queue-node allocation fails. Accepted children join
before the scope reports failure. `single_task` has no internal chunk admission
and needs only the scope record. Callback-created descendants can still exhaust
capacity in either mode; accepted descendants join even after a callback fails.

Input is borrowed: neither mode copies elements or extends caller storage
lifetime. Keep input alive through scope and descendant completion. An owning
parent payload remains retained through its attached scopes. Each logical chunk
uses a separate copied capture-free callable and an automatic access guard: read
for const input, write otherwise. The guard lasts through that callback and
releases on return. Callback-created children join the scope; returning from
a callback does not join its children before the next callback. Descendants
must obey ordinary borrowed-storage and access rules.

Statistics, observers, traces, scratch and completion callbacks describe actual
scheduler tasks. `single_task` creates one task identity and outcome, without
synthetic chunk events. Its callbacks share a context and task scratch arena;
scratch allocations can accumulate until scope cleanup. `chunks` has separate
child contexts, scratch arenas and outcomes. Callback-created tasks remain
individually observable. Handles retain ordinary post-runtime observation rules.

## Selecting a policy

Measure the actual callback, input sizes, shape, worker count and competing
work repeatedly. Grain bounds callback access extent and cancellation spacing;
element count alone does not estimate useful work. Retain explicit overrides
in consumers. There is no portable numeric crossover default.

The [range experiment](job_range_study.md) compares both supported policies with
producer-sequential work and benchmark-only static/cyclic/claiming runners.
The [policy measurements](job_range_policy_measurements.md) record repeated
synthetic crossover observations and their acceptance limits.
The [original measurements](job_range_measurements.md) show fewer tasks helping
fine-grain work, but contiguous partitions and large claims regressing uneven
coarse-grain work. Those runner assignments remain experimental. Current `chunks`
groups only ready publication and preserves separate logical task execution.
`single_task` offers an explicit
alternative preserving asynchronous submission and maximum callback size.

UI frame/layout/paint engines and the renderer recording adapter expose
[consumer overrides and acceptance probes](job_consumer_acceptance.md).
UI keeps its domain-specific dependency partitions and threshold rules;
the renderer adapter passes its maximum callback size directly to this API.

This API implements the explicit-policy portion of
[#46](https://github.com/ocarizr/atlas-ui/issues/46). It does not establish an
automatic algorithm, a reduced minimum profitable parallel job size or the
representative consumer speedup targets by itself. The consumer report records
resize/reflow, renderer and competing streamer comparisons against local
latency/memory goals. Routing small work to one task does not establish lower
parallel scheduler overhead. The
[final revision report](job_scheduler_revision_measurements.md) records the
measured scheduler improvements and the accepted limitations that concluded
#35, #42, #43 and #46. No automatic policy or new consumer default follows from
that acceptance decision.
