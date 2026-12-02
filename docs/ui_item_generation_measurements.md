# Item generation measurements

`atlas_ui_generation_benchmark` compares the native `generation_session` with
explicit keyed nested cells. Both own independent typed observable sources,
three-node templates, unequal item widths, one input handler per present cell,
and the same tree/input capacity. Both retain nodes across field changes and
moves, and use a subtree transaction for structural publication. Complete
replacement removes every insertion identity and reinserts the same keys.

Each sample includes source edits and flush, realization, snapshot capture,
layout, CPU paint and input preparation/lifecycle completion. Five warmup frames
precede 100 retained samples per case. Startup is reported separately. Every
frame checks cell counts, heterogeneous geometry and painter output against the
explicit tree. Smoke mode retains these checks with two samples. No timing
threshold determines success.

The run on 2026-12-02 used Windows x64, an Intel Core Ultra 7 265KF (20 logical processors),
MSVC 19.44.35229.0, the Release configuration and four injected job workers.
Generation remains serial; this workload establishes no crossover for parallel
entry preparation. Build and analysis processes were stopped during measurement.
Results are local observations, not a portable performance guarantee.

## Results

Fields update every width; values are microseconds. All cells are present, and
live nodes equal one host plus three nodes per realized cell.

| Records / realized | Live nodes | Generated P50 | P95 | P99 | Explicit P50 | P95 | P99 |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 1 | 3.3 | 4.3 | 5.1 | 3.3 | 3.6 | 6.0 |
| 5 | 16 | 47.2 | 58.6 | 62.6 | 48.4 | 57.3 | 62.0 |
| 10 | 31 | 37.8 | 55.4 | 123.6 | 38.7 | 56.8 | 124.1 |
| 128 | 385 | 476.8 | 592.4 | 696.7 | 416.5 | 511.6 | 558.1 |
| 256 | 769 | 1198.9 | 1382.2 | 1410.7 | 892.1 | 1081.9 | 1130.9 |

At the admitted maximum of 256 records:

| Change | Generated P50 / P95 / P99 (us) | Explicit P50 / P95 / P99 (us) | C++ requests/frame generated / explicit | Requested bytes/frame generated / explicit |
| --- | ---: | ---: | ---: | ---: |
| fields | 1198.9 / 1382.2 / 1410.7 | 892.1 / 1081.9 / 1130.9 | 363 / 392 | 577099 / 645718 |
| reorder | 1101.9 / 1352.3 / 1391.6 | 803.8 / 1010.6 / 1105.2 | 93 / 122 | 460113 / 528732 |
| replacement | 1565.1 / 1836.5 / 1968.8 | 1144.4 / 1427.8 / 1625.2 | 1645 / 650 | 804105 / 784660 |

Requested PMR memory after field-update frames (KiB, 1024 bytes):

| Records | Generated live / peak | Explicit live / peak |
| ---: | ---: | ---: |
| 0 | 543.6 / 544.4 | 543.6 / 544.4 |
| 5 | 552.0 / 1213.7 | 551.4 / 1212.4 |
| 10 | 560.3 / 1223.3 | 559.2 / 1220.8 |
| 128 | 757.6 / 1447.2 | 743.6 / 1417.0 |
| 256 | 930.0 / 1651.3 | 902.0 / 1591.1 |

The generated policy adds identity, source-observation and cleanup bookkeeping.
This run shows overhead against the explicit reference at the largest size;
there is no homogeneous-mode speedup claim. Complete replacement also has a
larger standard-heap allocation census because every entry receives fresh state.

## Memory and scope

PMR live/peak bytes include the source model, tree, input, layout, paint and
staging using the injected resource. All sizes reserve capacity for 256 cells
and old/new input coexistence, so an empty view still has a fixed reservation
cost. PMR peak includes warmup; global C++ allocation requests and requested bytes
cover only retained samples. They are requests, not OS allocations or live heap
bytes. Every case requires zero PMR live bytes after all owners and packets die.

The fixture has one source subscription in generated mode, no source subscription
in the explicit reference, and no factory resource leases or entry-local models.
Standard-heap metadata and control blocks are included in the global allocation
census, but PMR totals alone do not measure them. Schema compilation, XML/prepared
bootstrap, per-entry Lua/models, GPU work, storage latency and process RSS need
separate measurements. This is evidence for bounded native realization, not a
claim that homogeneous generation is faster than an explicit tree.

Allocation-failure tests separately cover every observed staging allocation,
including input semantic configuration, preservation of the previous publication,
retry, candidate release and final zero requested PMR bytes. These are behavioral
cleanup checks; their latency is not part of the steady-state timing distribution.

## Reproduction

Build the `atlas_ui_generation_benchmark` target in Release and run it without
arguments for JSON Lines output, or with `--smoke` for the CI parity/cleanup gate.
The target belongs to the `ui-content` component and its smoke test uses that
label. The output includes setup time, P50/P95/P99, logical/realized cells, live
nodes, source subscriptions, leases, requested PMR bytes and C++ allocation
requests for fields, reorder and complete replacement at 0, 5, 10, 128 and 256
records. The source width sequence is deterministic and uses no random seed.

## Vertical virtualization delivery

A second Release run on 2026-12-02 used the same Windows x64 processor, MSVC
toolchain and four injected workers described above. No build or analysis job
ran during measurement. The executable completed 42 cases with 100 measured
frames after five warmup frames: the original 30 generated/explicit cases and
12 new virtual cases. All parity, admission and complete PMR teardown checks passed.

The virtual viewport is 100 by 400 layout units, with two overscan cells per
edge and a fixed 256-node physical admission. Each widget has three nested
nodes plus one clipped outer cell. Fixed cells have height 20; variable cells
read a typed height of 20 through 26 from the collection. Every frame scrolls;
every fifth frame changes one height and every seventh frame reorders a record.
The table reports the final realized/node counts, which vary with intersection.
Each virtual host has one source subscription and no external resource leases.
PMR peak accounting includes warmup frames after setup.

| Logical records | Extents | Realized / nodes | Setup (us) | P50 / P95 / P99 (us) | PMR live / peak (KiB) | C++ requests / bytes per frame |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 0 | fixed | 0 / 2 | 165.6 | 2.7 / 3.8 / 4.3 | 271.3 / 272.8 | 5.0 / 808 |
| 0 | variable | 0 / 2 | 46.9 | 2.7 / 2.8 / 2.9 | 271.3 / 272.8 | 5.0 / 808 |
| 5 | fixed | 5 / 22 | 79.0 | 61.5 / 72.0 / 75.9 | 289.3 / 400.7 | 77.5 / 497675 |
| 5 | variable | 5 / 22 | 78.5 | 60.7 / 73.1 / 81.2 | 289.5 / 401.1 | 77.7 / 497707 |
| 10 | fixed | 10 / 42 | 73.0 | 79.4 / 90.7 / 97.6 | 307.3 / 420.0 | 83.5 / 498287 |
| 10 | variable | 10 / 42 | 79.3 | 61.0 / 77.1 / 81.8 | 307.7 / 420.8 | 83.7 / 498322 |
| 1000 | fixed | 25 / 102 | 237.0 | 163.7 / 250.0 / 273.0 | 451.3 / 663.6 | 130.4 / 504768 |
| 1000 | variable | 23 / 94 | 329.9 | 147.1 / 297.7 / 347.8 | 483.4 / 731.0 | 123.9 / 503232 |
| 4096 | fixed | 25 / 102 | 867.1 | 152.2 / 362.1 / 490.1 | 741.5 / 1509.7 | 130.4 / 504768 |
| 4096 | variable | 23 / 94 | 1472.7 | 149.8 / 687.1 / 745.7 | 894.6 / 1662.8 | 123.9 / 503232 |
| 65536 | fixed | 25 / 102 | 14901.6 | 137.8 / 3055.2 / 5796.8 | 6501.5 / 18789.7 | 130.4 / 504768 |
| 65536 | variable | 23 / 94 | 19154.6 | 159.8 / 9099.8 / 11668.6 | 9054.6 / 21372.3 | 123.9 / 503232 |

Virtual setup includes source/schema construction, exact geometry indexing and
the first window publication. Timed updates include source edits/flush, generation,
capture, layout, CPU paint and input lifecycle. The independent serial prefix
reference checks all logical heights, realized positions and node counts after
timing. Separate fixed/variable unit tests compare virtual geometry and scroll
extents against a fully realized ordinary tree. A full 65,536-widget reference
would exceed the bounded tree admission and is not constructed by this benchmark.

Realization stayed at or below 25 widgets (102 nodes), independent from the
large logical count. Source captures and variable geometry remain O(N) metadata;
the growing PMR footprint and high update percentiles at 65,536 records make
that cost explicit. Source changes rebuild numeric geometry, while scroll-only
updates reuse it. These observations establish bounded physical realization,
not constant total memory, constant source-update latency, a speedup against
fully authored trees, or a justified crossover for parallel preparation.

Requested PMR bytes include source/model and UI storage; standard-heap request
counts include setup-independent frame allocations outside PMR. They are not
retained bytes or process RSS. The benchmark owns no local models, Lua behaviors,
external resource leases, storage requests or GPU work. Failure/retry allocation
coverage belongs to the deterministic tests rather than these success timings.
