# Task binding and context ownership costs

## Implementation

Small trivially copyable task inputs can live directly inside their type-erased
callable. The binding path no longer creates a separate shared payload for
inputs up to five pointer slots (40 bytes on the validated x64 target).
Completion binding uses one pointer slot because it also retains the source
handle and outcome filter. Both paths require copyable, trivially copyable
input/callable types, pointer-compatible alignment and a callable no larger than
one pointer slot. These are compile-time storage choices, not range/grain or
callback-cost heuristics.

The existing stable shared-payload path remains for nontrivial, move-only,
large or overaligned values/callables. The type-erased body remains
`std::function`; its small-object behavior is implementation-specific. Native
tests verify zero binding allocations for the selected scalar cases on the
validated MSVC standard library. There is no universal C++ allocation guarantee
or new application allocator requirement.

Task bodies retain inline data at a stable address while executing and joining
descendants. Attached children can borrow fields of that data through the scope
join, including after the parent's body returns a failure. Body retirement still occurs
outside scheduler locks and before terminal publication. Borrowed pointees/spans
remain the caller's responsibility; avoiding a payload allocation does not
extend the underlying input lifetime. Callback filtering, source ownership,
error selection, admission charges, labels and task identities are unchanged.

`job_context` capability checks compare immutable weak-owner identity with the
executor's currently retained task. This rejects saved/foreign contexts without
temporary strong task owners for cancellation, priority, access and scratch
operations. Ownership identity, rather than a reused object address, defines
the match. During a valid callback, the executor retains both task and runtime;
access and scratch can use that runtime without another shared ownership
round trip. Submissions and continuations still acquire the ownership required
by their asynchronous lifetime.

Access descriptor validation remains active when checking is compiled out.
Only a nonzero live-registration token needs a registry-retaining guard. An
empty or otherwise unregistered guard no longer keeps checker storage alive
after runtime teardown. Registered guards retain the registry and existing
conflict/escape detection; these changes do not disable the checker or relax
callback-context validation.

Submission scaffolding and task-owned dependency chains allocate only populated
links. Ready queues likewise avoid heap sentinels and transfer stable prepared
nodes in O(1), including arbitrary pending graph entries. No allocation or user
destruction moves into scheduler critical sections. Late dependencies,
notifications and descendants retain their ownership rules.

Range roots borrow their active label and fit the expanded inline payload budget.
Ready chunk admission stages at most eight children on the worker stack, then
publishes the prepared prefix under one mutex acquisition. Direct-task capacity
ownership lives inline in its existing cycle marker. See the
[storage contract](job_task_storage.md) for lifetime and partial-failure semantics,
and the [revision measurements](job_scheduler_revision_measurements.md) for costs
and the final acceptance decision.

## Validation and comparison

Test-first checks exposed the old scalar binding allocations and zero-token
registry retention. New lifetime checks cover saved-context rejection inside
another callback, inline data borrowed by children after successful/failed body
return, and overaligned fallback input. Existing dependency, cancellation,
failure, retained-handle, observer, capacity and cleanup coverage also applies.

Compare unchanged `--task-storage-study` reports for ordinary roots, dependency
chains and registered callbacks over one/four workers and one/four producers.
Compare the [consumer probes](job_consumer_acceptance.md) on identical UI and
renderer workloads, preserving all execution overrides and performance goals.
Alternate complete reference/candidate processes, retain raw samples and
binary/source provenance, and separate allocation censuses from timing. Fewer
requests alone do not establish useful-work or consumer acceptance.

The [earlier comparison](job_orchestration_measurements.md) records the complete
task-wave matrix, consumer comparisons and repeated tail checks. Independent-root
allocation requests fell by 40% on the validated target, with lower root-wave
latency. Those figures describe that earlier revision, not the current full
implementation. The [final revision report](job_scheduler_revision_measurements.md)
adds compact queues, inline capacity ownership and grouped publication. It
records the accepted gains and limitations: the original consumer speedup goals
remain unmet and some chain tails regress. The related issues are complete
under the revised scope; these gaps are not outstanding delivery requirements.
