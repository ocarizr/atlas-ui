# Range orchestration experiment

This benchmark supports [#42](https://github.com/ocarizr/atlas-ui/issues/42).
Its alternatives are local to the benchmark executable. The supported
`parallel_for`, scheduler, admission policy and public observation contracts are
unchanged. The earlier [allocation-pool study](job_allocation_measurements.md)
remains separate evidence.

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

Full mode sweeps 257/8192 elements, grains 32/512, zero/32 arithmetic rounds,
one/four workers, one/four producers and regular/uneven work. Empty and tiny
cases additionally use one worker/producer and eight rounds. Uneven work places
eight times the arithmetic in the first quarter of the range. Inputs use seed 42.
Every element is checked against the same sequential arithmetic kernel after
every wave. Different producer counts scale total useful work with producer count;
compare strategies within a case before comparing throughput across cases.

## Alternatives and observations

| Strategy | Assignment | Observable scheduler tasks per nontrivial range |
| --- | --- | --- |
| `sequential` | Execute logical chunks on the producer | None |
| `chunks` | Supported public `parallel_for` | Root plus one child per chunk |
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

The supported baseline retains its individual chunk labels, task states and join
markers. Runners retain individual runner states with a shared borrowed range;
they do not provide individually observable chunk handles. Their terminal
identity, statistics and traces describe runners. A failure is attributed to the
runner label, and parent error selection uses runner admission order. This differs
from selecting the earliest failed chunk by chunk admission order. A runner also
stops processing its remaining assigned chunks when its body throws.

These differences prohibit substituting a runner implementation for the public
range path based only on this throughput experiment. Any production proposal
must specify logical chunk identity, failure selection and reporting, descendant
input/scratch ownership, observer/statistics accounting, cancellation responsiveness
and capacity reservations. Existing public direct handles must still survive
runtime teardown. Batched publication with preserved chunk identities has not
been implemented by this experiment.

## Intervals and schema

Each case owns persistent workers and producers. Input/output vectors, producer
creation and worker startup are outside measurement. Three warmup waves per
strategy precede two smoke or 100 full timing waves per strategy. Every sample
rotates the first strategy and reverses order on alternating waves. No trace or
scheduler profiler is enabled. Declared-access checking follows the reported build
policy; Release AUTO disables it.

`<job_range_study schema_version="1">` records compiler, configuration, logical
hardware threads, checker policy, seed and warmup count. Each `<case>` records
size, grain, arithmetic rounds, worker/producer counts and shape. Its `<sample>`
records strategy, sample index, `elapsed_ns`, `submission_ns` and `verified="1"`.

Elapsed time starts before releasing producers and ends after waiting for root
handles, runtime idle and result-handle cleanup. It includes coordinator barriers.
Submission is the slowest producer's root API-call interval. For sequential work
it is that producer's kernel duration. Root submission does **not** include all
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
choose a production policy or satisfy [#35's acceptance gate](https://github.com/ocarizr/atlas-ui/issues/35).
