# Task binding and context ownership costs

## Implementation

Small trivially copyable task inputs can live directly inside their type-erased
callable. The binding path no longer creates a separate shared payload for
inputs up to three pointer slots (24 bytes on the validated x64 target).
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
join, including after the parent's body throws. Body retirement still occurs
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

Submission scaffolding also prepares transient link lists only when needed.
Prerequisite submissions construct their pending/retired lists before acquiring
the commit mutex; attached children similarly construct a parent-edge list before
publication. Independent roots with no prerequisites construct neither. This
avoids empty-list sentinel allocations on the validated standard library without
moving allocation or user destruction into scheduler critical sections.
Task-owned lists still support late dependencies, notifications and descendants.
Admission charges and partial child admission are unchanged.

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

The [measured comparison](job_orchestration_measurements.md) records the complete
task-wave matrix, consumer comparisons and repeated tail checks. Independent-root
allocation requests fell by 40% on the validated target, with lower root-wave
latency. Consumer goals remain unmet and some tail observations regress.
