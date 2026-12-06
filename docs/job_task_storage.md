# Direct-task and dependency storage

This delivery of [#42](https://github.com/ocarizr/atlas-ui/issues/42) reduces
ordinary task metadata and preparation costs. Public task, dependency and
completion-registration APIs are unchanged, including registration after source
completion. The [measurements](job_task_storage_measurements.md) separate independent
tasks, chains without completion registrations and tasks with registered callbacks.

## Storage and lifetime

Every source retains an immutable 64-bit origin token for late registration
validation. The token is cached per thread, issued from a saturating counter once
per thread, and never reused after thread exit. Ordinary task preparation copies
a scalar; it no longer retains a shared thread object or queries the OS thread ID.
Eliminating all origin information would violate same-origin registration.
Token exhaustion rejects preparation before publication.

An immutable runtime-local creator task ID replaces a weak creator reference and
the separate child flag. Registration for a scoped child requires the active
runtime and creator ID to match. Parent join ownership remains a separate strong
reference until completion; creator IDs do not replace that join.

Common task state retains one nullable delivery pointer. Delivery-only fields live
in its optional notification record: mailbox ownership,
owner-exit error, diagnostic origin thread ID and delivery flags. Ordinary sources
never allocate this record. Registering a callback creates a separate notification
task and its record before publication; it does not add a delivery record to the
source. Dependency publication still updates an unfinished source's subscriber
links. The record stays with its notification result, preserving repeated
observation and registration on completed notification handles.

The per-thread caller-mailbox registry is also optional. A coordinator that only
submits ordinary jobs or checks for pending delivery does not construct the
registry's list. Its first registration attempt needing a mailbox creates it;
origin exit still retires registered mailboxes and abandons undeliverable
notifications. A later admission failure can leave the registry/mailbox available
for reuse without publishing a notification task. Worker mailboxes remain
preallocated by the runtime; this change does not make all mailbox storage lazy.

Zero prerequisites return before constructing a deduplication index. One
prerequisite uses an inline retained owner instead of a hash set and dynamic owner
vector. Successor-link and cycle-edge nodes are still prepared before publication.
Multiple prerequisites retain stable deduplication and ordering. Cycle markers
remain separate weak-traversal records so retiring them under the scheduler lock
cannot destroy user task state.

Subscriber/cycle chains now own only populated singly linked nodes. Empty chains
and submission scaffolding allocate no sentinels. Ready queues use doubly linked
prepared nodes so FIFO append, arbitrary pending-graph release and weighted
selection remain O(1). Empty queues allocate no head node. Transfers preserve
payload addresses and perform no callback copies or destruction. Queue and chain
teardown is iterative; user-owned callbacks/errors retire outside scheduler locks.

Direct-task admission ownership is inline in its existing cycle marker. The
marker is the task state's first member so it releases its indivisible charge
after the other members, or later if an unfinished parent/dependent retains it.
This removes a separate heap lease and duplicate shared lease ownership without
weakening capacity lifetime. Legacy callbacks and sealed graphs retain their
shared leases. Record units and atomic reservation/rejection semantics remain
defined by the [admission guide](job_admission.md).

Trivially copyable payloads up to five pointer words, with pointer-compatible
alignment and a small trivially copyable capture-free function, use direct binding.
This fits the validated MSVC `std::function` inline budget, including a range
root's span, policy and function. Nontrivial, larger and over-aligned inputs retain
stable shared storage. Inline byte capacity is a toolchain observation, not a
portable guarantee that every qualifying callable allocates zero bytes.

Range roots borrow their immutable active task label instead of owning a duplicate
label in their payload. Ready chunks are staged in groups of at most eight on the
worker stack; preparation remains outside the scheduler mutex. One commit lock
publishes each group's prepared prefix in original registration order and groups
ready notifications. Every chunk remains a separate observable task with its own
access guard, maximum grain and join contribution. No runner hides logical chunks.
The adapter acquires active context/runtime ownership once per group and avoids
constructing discarded return handles for internal chunks. The task states remain
fully owned through execution, observation and parent joining.

An individual failed submission still publishes no task and restores its charge.
Within a ready range group, later preparation or identity failure commits the
earlier prepared prefix, rejects the remaining entries and fails the parent only
after accepted children join. Buffering a later label/callable failure also flushes
the earlier buffered prefix; an earlier admission failure takes precedence.
Partial writes remain visible. See the [notification contract](job_scheduling.md)
for targeted coordinator waits and [the revision measurements](job_scheduler_revision_measurements.md)
for allocation, contention, latency and remaining shared acceptance results.

## Probe

Configure `jobs-benchmark` and use an out-of-tree Release build with the
[Windows toolchain](windows_development.md) and pinned dependencies:

```powershell
. ./scripts/initialize_toolchain.ps1
cmake -S . -B ../atlas-task-build -G 'Visual Studio 17 2022' -A x64 -DATLAS_COMPONENTS=jobs-benchmark
cmake --build ../atlas-task-build --config Release --target atlas_jobs_benchmark
../atlas-task-build/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --task-storage-study > ../task-storage.xml
ctest --test-dir ../atlas-task-build -C Release -L '^jobs-benchmark$' --no-tests=error --output-on-failure
$env:ATLAS_JOBS_BENCHMARK = (Resolve-Path ../atlas-task-build/benchmarks/jobs/Release/atlas_jobs_benchmark.exe).Path
python -m pytest tests/tooling/test_task_storage_study.py
```

The matrix has 24 cases: one/four workers, one/four persistent producers, zero/128
arithmetic rounds and three topologies. Each producer submits 128 useful bodies,
retaining all source handles through idle and cleanup:

| Topology | Sources | Completion registrations |
| --- | --- | --- |
| `roots` | 128 independent roots | None |
| `chain` | One root and 127 single-predecessor tasks | None |
| `callbacks` | 128 independent roots | One origin-affine notification per source |

Callback cases admit twice as many scheduler tasks. Producers pump and join their
own notifications; workers never block on those deliveries. Arithmetic uses the
logical index plus 42, with the same kernel in all topologies and verification.
Every wave checks outputs, notification counts and submitted-task totals. This
verifies scheduling equivalence, not an independent arithmetic implementation.
Zero rounds still bind input, declare access and write the seeded result; they
do not represent an empty C++ task body.

Workers, producers and output/handle vectors are created outside measurement.
Each case has three warmup waves, 100 timing waves and one separate allocation
census. `--task-storage-study-smoke` retains all cases with two timing waves; CI
uses it for correctness without timing thresholds. Counters are disabled during
timings. No observer, native trace or scheduler profiler is enabled. Record
checker policy and instrumentation flags when comparing builds.

`<job_task_storage_study schema_version="1">` records compiler, configuration,
checker policy, hardware threads and tasks per producer. Each `<case>` records
topology, workers, producers and rounds. Each `<sample>` reports:

- `submission_ns`: maximum producer interval for submitting the batch, including
  callback registration where applicable; it excludes producer waits.
- `elapsed_ns`: coordinator start barrier through producer joins, runtime idle
  and handle release, including barriers and callback delivery.

Output reset, verification and XML formatting are outside the intervals. The two
intervals overlap and must not be added or subtracted to infer scheduler-stage
cost. These are batch distributions, not individual API-call distributions.

One `<census requests="..." requested_bytes="..."/>` per case comes from a separate
wave with the same work and cleanup boundaries. The [replacement-new exclusions](job_workloads.md#allocation-counter)
apply: successful requests/bytes are not live bytes, retained bytes or RSS. Warmup
excludes first-thread token and mailbox creation. The separate fault-injection
executable intercepts origin-side ordinary allocations only; it changes neither
the production library's allocator nor this probe.
Its failure matrix runs with STL iterator debugging disabled in Release and
Release ASan, independently of the Atlas declared-access checker. Checked-STL
builds skip those cases because iterator-proxy allocation can occur inside
`noexcept` constructors; ordinary Debug ASan behavior is checked separately.

Compare baseline/candidate binaries in alternating process order. Compute
nearest-rank percentiles per run and report paired ratios. Retain raw XML, UTC
time, source revision and binary hashes. This matrix does not establish consumer
budgets, UI frame performance, a minimum profitable grain or individual API latency.
