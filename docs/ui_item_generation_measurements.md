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
