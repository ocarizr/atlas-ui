# Windows file read study

The streamer opens, validates, reads and closes a handle per request. This
study measures that path and estimates the savings when several logical
requests can share a native read. See [STR-02](https://github.com/ocarizr/atlas-ui/issues/60).

## Reproduce

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc -B build/streaming-study -DATLAS_COMPONENTS=streaming
cmake --build build/streaming-study --config Release --target atlas_streaming_file_read_study
build/streaming-study/benchmarks/streaming/Release/atlas_streaming_file_read_study.exe |
    Set-Content build/streaming-study/file-reads.csv
```

The executable creates an isolated 2 MiB fixture with repeatable content. Each
batch submits four 4 KiB reads before polling IOCP, or submits one span covering
the same four logical ranges. Requests in a batch start 4 KiB apart in the
adjacent workload and 16 KiB apart in the gapped workload. Both use the same
sequence of fixture offsets. The study exercises both loose path lookups and
versioned snapshots using the production native backend.

Sample 0 warms up each pair. Samples 1–7 each contain 256 batches and alternate
which policy runs first. The clock covers submission through terminal
completion, including native request allocation and handle closure. Setup,
logical request construction and byte verification happen outside the clock.
The CSV reports time inside each adapter call, including the completion wait in
`dequeue_us`. For a versioned source, `open_us` includes identity, timestamps
and extent validation. `size_us` measures the subsequent range size query.
These are owner-thread timings. `physical_bytes` counts bytes submitted to
`ReadFile`, including any gaps.

The study checks exact contents, one terminal completion per submitted span,
native call counts and returned buffer reservations. CTest runs a short
`--smoke` case with the same checks and no timing threshold.

## Measurements

Windows x64 build 26300, NTFS temporary volume, MSVC 19.44 Release. Each timing
is the median of seven warm-cache samples in milliseconds per 1,024 logical
reads.

| Source | Layout | Policy | Read calls | Submitted MiB | Wall | Open | Size | Associate | Submit | Dequeue | Close |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Loose | Adjacent | Individual | 1,024 | 4 | 56.14 | 44.95 | 1.79 | 0.69 | 2.65 | 0.31 | 4.64 |
| Loose | Adjacent | Grouped | 256 | 4 | 15.07 | 11.79 | 0.46 | 0.18 | 0.84 | 0.08 | 1.23 |
| Versioned | Adjacent | Individual | 1,024 | 4 | 61.71 | 50.71 | 1.47 | 0.72 | 2.70 | 0.31 | 4.62 |
| Versioned | Adjacent | Grouped | 256 | 4 | 16.02 | 13.04 | 0.35 | 0.18 | 0.82 | 0.08 | 1.22 |
| Loose | Gapped | Individual | 1,024 | 4 | 52.36 | 42.07 | 1.69 | 0.67 | 2.53 | 0.30 | 4.48 |
| Loose | Gapped | Grouped | 256 | 13 | 15.04 | 11.53 | 0.46 | 0.18 | 1.25 | 0.08 | 1.24 |
| Versioned | Gapped | Individual | 1,024 | 4 | 63.15 | 52.44 | 1.47 | 0.70 | 2.75 | 0.32 | 4.69 |
| Versioned | Gapped | Grouped | 256 | 13 | 16.32 | 12.93 | 0.36 | 0.18 | 1.28 | 0.08 | 1.29 |

## Decision

Opening and version validation dominate the measured individual reads. A
preplanned adjacent span cuts native read and open calls by 75% with the same
submitted bytes. The gapped span also saves calls and submits 3.25 times as many
bytes. The experiment used one small buffered file with all four requests known
at submission. It leaves cold storage, real request arrival patterns,
per-consumer result splitting and job dispatch unmeasured.

Keep per-request acquisition in production. An idle versioned handle with the
current sharing flags would extend writer exclusion beyond completion. A
cached loose handle could keep reading the old object after path replacement.
Any handle cache would have to preserve both path resolution and version
validation, and keep each active request's resources until native completion.
The aggregate open and validation timing cannot quantify how much of that cost
such a cache could safely remove.

Adjacent ranges on the same source generation are the candidate for production
measurement when representative traces show that they are ready together.
Any implementation needs independent request completion and cancellation,
bounded output accounting and retention of the shared operation until IOCP
acknowledgment, including during shutdown. The warm gapped result alone is
insufficient to justify reading across gaps.
