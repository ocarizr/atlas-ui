# Renderer jobs adapter

Link `atlas::renderer_jobs` to record coarse command batches through an existing
`atlas::jobs::job_system`. The application owns the pool and passes
`renderer_jobs::executor{pool.dispatcher()}` to `pass_renderer::try_submit` with a
measured `recording_options` policy. The adapter preserves dispatcher options,
uses capture-free joined ranges and creates no threads or graphics services.

The optional second constructor argument is `jobs::range_policy{grain, execution}`.
The default `{1, chunks}` retains individual recording jobs. `single_task` runs
the same bounded callbacks in order on one scheduled worker task, preserving
coordinator-only submission and joins. Use `valid()` to check grain and assignment before
submitting work. `execute` returns `recording_errc::invalid_policy` for an invalid
policy before touching the borrowed tasks. An empty valid range succeeds.
See the [range contract](../../docs/job_range_policy.md) and
[consumer acceptance](../../docs/job_consumer_acceptance.md).

The adapter checks `jobs::is_coordinator_thread()` and task pointers before
calling `try_parallel_for`. Admission failures such as a stopped dispatcher or
[capacity exhaustion](../../docs/job_admission.md) return an explicit
`recording_result`. Once admitted, the adapter joins accepted work through
`wait_result()`, including on cancellation or failure. A repeated task claim
reports `already_started` and preserves its original outcome.

Workers perform CPU recording only. The renderer coordinator owns resource
validation, queue submission, GPU waits and lifetime publication. The pool must
outlive the adapter's use. See [parallel recording](../../docs/renderer_recording.md).
