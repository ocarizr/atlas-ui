# Atlas Jobs Diagnostics Adapter

An optional C++20 integration between independent `atlas::jobs` and
`atlas::diagnostics` packages. Jobs itself keeps its standard-library-only
dependency surface. Diagnostics has no scheduler dependency.

The adapter headers now forward-declare the observer, snapshot and
diagnostic destinations. Include the headers for the objects you create
or inspect directly. In particular, include `<atlas/jobs/job_trace.hpp>`
for a complete snapshot and `<atlas/jobs/job_system.hpp>` to submit work.
A client with unwinding disabled can carry an observer or borrow a
snapshot. Check the returned `trace_status` before using a causal trace. Export requires a stream with exceptions disabled.

```cpp
#include <atlas/diagnostics/logging.hpp>
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>

auto log = std::make_shared<atlas::diagnostics::logger>();
auto capture = std::make_shared<atlas::diagnostics::profiler>();
atlas::jobs::job_system_options options;
options.worker_count = 4;
options.observer = atlas::jobs_diagnostics::make_observer(log, capture);
atlas::jobs::job_system runtime{options};

runtime.dispatcher().run("update", [](atlas::jobs::job_context&) {}).wait();
runtime.wait_idle();
if (!log->flush() || !capture->write_chrome_trace(storage_stream)) {
    report_export_failure();
}
```

Supplying no destinations returns an empty observer. The observer keeps destinations alive.
The game/editor composition root currently injects the logging destination; capture
is enabled by supplying a profiler when build policy permits probes. A profile-only
adapter request returns null when probes are compiled out or the capture is disabled.
A logger-only request returns null when every emitted jobs severity is filtered.
The adapter never creates a global capture or opens files.

Completed direct tasks generate an execution duration and a completion instant.
Job/parent IDs, outcome, priority, dependency wait, ready-queue wait, join and total
time accompany events. Suppressed bodies have zero-duration events in
`jobs.suppressed`; a running job that cooperatively cancels still has its real body
interval. Completion instants run on the finishing thread, while body intervals
use the original execution thread, including caller callbacks joined by workers.
Lifetime is metadata, not an overlapping CPU-execution span.

Failed tasks log at error, skipped tasks at warning, and successful/cancelled tasks
at debug. Failure logs include the scheduler code, numeric origin and callback
detail. Legacy failures carry the `legacy_exception` code. Inspect the original cause
on the coordinator through the task handle when needed. Observation/output failure does not rewrite job
results. This version observes direct dispatch, ranges, children and notifications;
legacy `submit`/sealed-graph callbacks retain their earlier instrumentation contract.

The underlying `job_observer::completed()` hook runs after terminal publication,
outside scheduler locks. Borrowed event views are valid only during that call.
Observers must be noexcept, finite, and must not wait on scheduler work, use saved
job contexts, or perform external I/O. `handle.wait()` observes the source result;
`wait_idle()`/`shutdown()` additionally drain accepted observer deliveries. A
nonreturning observer can prevent draining; arbitrary user code cannot be made
nonblocking by the scheduler.

Instrumentation is opt-in, allocates while capturing/logging, and changes timings.
Measure scheduler performance with and without it. Capture limits/drops and logging
errors must remain visible to diagnostics consumers. The terminal observer does not
provide live editor visualization or dependency flows. The separate `write_causal_trace`
adapter exports dependencies and descendant joins from bounded native snapshots with
runtime/batch identities. Opt-in scheduler histograms attribute lock contention,
preparation, dispatch and completion. See [causal profiling and instrumentation
cost](../../docs/job_profiling.md) for contracts, disabled paths and repeatable probes.
Consumer frame budgets are not established by these observations.

Build/install `atlas_jobs` 2.x and `atlas_diagnostics` 0.3.x first, then configure
this directory with their install prefixes in `CMAKE_PREFIX_PATH`. Consumers use
`find_package(atlas_jobs_diagnostics 2.0.0 CONFIG REQUIRED)` and link
`atlas::jobs_diagnostics`. Jobs 2.0 removes exception ownership from the terminal event. Rebuild observers and read `event.failure` for the numeric cause.
Rebuild the adapter and clients with matching headers and binaries.

See [library diagnostics and build policy](../../docs/diagnostics_policy.md) for optional destinations, `ATLAS_PROFILING=auto|on|off`, trace export and CPU/async timing semantics.
