# Range orchestration experiment

`atlas_jobs_benchmark --range-study` compares the supported `parallel_for` with
benchmark-only runner assignments for [#42](https://github.com/ocarizr/atlas-ui/issues/42).
It records output equivalence, elapsed time, root submission time and allocation
requests. Schema 2 adds the supported explicit `single_task` policy alongside
`chunks`; see the [policy contract](job_range_policy.md).
See the [results](job_range_measurements.md) for the measured tradeoffs and the
[earlier allocation-pool study](job_allocation_measurements.md) for pooling evidence.
The [schema-2 policy measurements](job_range_policy_measurements.md) compare the
explicit single-task path with retained chunk dispatch across four work costs.

## Reproduction

Configure `jobs-benchmark`, build Release and run with other builds and tests
stopped. Place the build and raw reports in a caller-selected output directory.
Use the [Windows toolchain](windows_development.md) and pinned dependencies.

```powershell
. ./scripts/initialize_toolchain.ps1
cmake -S . -B ../atlas-range-build -G 'Visual Studio 17 2022' -A x64 -DATLAS_COMPONENTS=jobs-benchmark
cmake --build ../atlas-range-build --config Release --target atlas_jobs_benchmark
../atlas-range-build/benchmarks/jobs/Release/atlas_jobs_benchmark.exe --range-study > ../range-study.xml
ctest --test-dir ../atlas-range-build -C Release -L '^jobs-benchmark$' --no-tests=error --output-on-failure
$env:ATLAS_JOBS_BENCHMARK = (Resolve-Path ../atlas-range-build/benchmarks/jobs/Release/atlas_jobs_benchmark.exe).Path
python -m pytest tests/tooling/test_range_study.py
```

The short `--range-study-smoke` mode checks empty input, a single partial chunk,
the final partial chunk of a 257-element range, regular and uneven work, one/four
workers and one/four producers. Ordinary CTest uses this mode for correctness,
without timing thresholds. Python schema checks require the explicitly selected
binary; repository tooling runs skip those checks when no binary is selected.

Full mode has 128 combinations of 257/8192 elements, grains 32/512, zero/8/32/128
arithmetic rounds, one/four workers, one/four producers and regular/uneven work.
Four additional cases cover 0/17 elements with both shapes, grain 32, eight rounds
and one worker/producer. Smoke uses those four cases plus eight combinations of
257 elements, grain 32, eight rounds, one/four workers and one/four producers.
Uneven work multiplies arithmetic rounds by eight in the first quarter of the
range. Each element's initial value is its zero-based index plus 42; no random
generator is used. With zero rounds, regular and uneven kernels are identical.
Every element is checked against the same sequential arithmetic kernel after
every wave. Different producer counts scale total useful work with producer count;
compare strategies within a case before comparing throughput across cases.

## Alternatives and observations

| Strategy | Assignment | Observable scheduler tasks per nontrivial range |
| --- | --- | --- |
| `sequential` | Execute logical chunks on the producer | None |
| `chunks` | Supported public `parallel_for` | Root plus one child per chunk |
| `single_task` | Supported explicit policy, bounded callbacks on one worker | Root only |
| `partitions` | Assign contiguous chunk intervals to runners | Root plus at most worker-count children |
| `cyclic` | Assign strided chunk indices to runners | Root plus at most worker-count children |
| `claim_1` | Claim one chunk per relaxed atomic increment | Root plus at most worker-count children |
| `claim_8` | Claim eight chunks per relaxed atomic increment | Root plus at most worker-count children |

Empty jobified input still admits a root. Input at or below the grain executes
on that root without children. Static and dynamic runners check cancellation
between logical chunks and declare access to each chunk separately. Claims share
one counter per range; concurrent producers do not share a global claim counter.
Runner count is per producer, so four producers can admit four times the worker
count. Assignment does not assume a runner is pinned to a worker.

The public API returns a joining root handle. Its baseline children retain
individual chunk labels, task states and join markers, observable through task
diagnostics. The alternatives create runner children over a shared borrowed range;
their terminal identities, statistics and traces describe runners rather than
logical chunks. A failure is attributed to the runner label, and parent error
selection uses runner admission order. This differs
from selecting the earliest failed chunk by chunk admission order. A runner also
stops processing its remaining assigned chunks when its body returns a failure.

These observation differences limit what the throughput comparison establishes.
A production proposal must specify logical chunk identity, failure selection and reporting, descendant
input/scratch ownership, observer/statistics accounting, cancellation responsiveness
and capacity reservations. Existing public direct handles must still survive
runtime teardown. Batched publication with preserved chunk identities has not
been implemented by this experiment.

## Intervals and schema

Each case owns persistent workers and producers. Input/output vectors, producer
creation and worker startup are outside measurement. Three warmup waves per
strategy precede two smoke or 100 full timing waves per strategy. The starting
strategy rotates and odd samples traverse the list in reverse. With seven
strategies, every strategy starts over fourteen samples. Schema 1 had six
strategies and only three starting positions; historical reports retain that
limitation. No trace or scheduler profiler is enabled. Declared-access
checking follows the reported build policy; Release AUTO disables it.

`<job_range_study schema_version="2">` records compiler, configuration, logical
hardware threads, checker policy, seed and warmup count. Each `<case>` records
size, grain, arithmetic rounds, worker/producer counts and shape. Its `<sample>`
records strategy, sample index, `elapsed_ns`, `submission_ns` and `verified="1"`.

Elapsed time starts before releasing producers and ends after waiting for root
handles, runtime idle and result-handle cleanup. It includes coordinator barriers.
`submission_ns` is the maximum producer interval in that wave: the root API call
for jobified work or the kernel for sequential work. Root submission excludes
asynchronous child preparation/publication. Neither number is an exact
decomposition of scheduler cost. Output poisoning, oracle work, verification and
XML serialization are outside the intervals. The shared kernel permits a valid
equivalence check, not an independent verification of the arithmetic algorithm.

One separate census wave per strategy reports `<census>` request count, requested
bytes and actual submitted task count. The [replacement-new exclusions](job_workloads.md#allocation-counter)
apply. Counters are off throughout primary timing. These totals do not measure
live memory, retained bytes or RSS. Unlimited admission's `remaining_records=0`
does not measure retained storage.

Separate `<lifecycle>` waves enable a 65,536-record admission budget, require a
nonzero observed peak for jobified strategies and require all reservations to be
released after idle and handle cleanup. They are outside primary timings/censuses.
Their `peak_records` is the cumulative peak of that bounded runtime as strategies
run in report order, not an isolated per-strategy memory maximum. Both native smoke
and Python checks reject unexpected task counts or leaked reservations.

Retain raw reports, UTC collection time, source revision, executable SHA-256,
hardware, power policy and compiler flags when collecting evidence. Compute
P50/P95/P99 independently by nearest rank within each case/strategy/run; preserve
run-level ratios rather than pooling runs. Smoke's two samples are correctness
evidence only. The [measurement report](job_range_measurements.md) records the
current local observations and their limits.

The experiment does not exercise representative UI frames, competing storage,
failure injection, urgent arrivals or measured cancellation latency. It does not
choose an automatic production policy or satisfy [#35's acceptance gate](https://github.com/ocarizr/atlas-ui/issues/35).
