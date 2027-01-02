# Asset and host memory audit

Stage 7 of 7 of the [memory inventory](memory_audit.md) covers asset catalogs,
package writing, bundle cipher ownership, application bootstrap, editor history
and generated preview messages. These six targets complete the library survey
for [#116](https://github.com/ocarizr/atlas-ui/issues/116).

## Reproduction

Use Windows x64, MSVC 14.44, SDK 10.0.26100.0 and Ninja Release with
`BUILD_TESTING=ON`, `ATLAS_BUILD_BENCHMARKS=ON` and `ATLAS_PROFILING=auto`
(off in Release). Select `asset-catalog;asset-crypto;asset-bundles;application;editor-flow;ipc`.
From the build directory run the following commands.

```powershell
cmake --build . --target atlas_assets_memory_benchmark atlas_bootstrap_memory_benchmark atlas_history_memory_benchmark atlas_handshake_memory_benchmark
1..5 | ForEach-Object {
    ctest -V --no-tests=error -R 'atlas_(assets|bootstrap|history|handshake)_memory_benchmark[.]smoke'
}
```

Each row below summarizes five fresh processes in fixed scenario order.
Allocation counts and byte values agreed across all five runs. Times are
instrumented medians in microseconds with observed ranges where indicated.
The C++ [counter](../benchmarks/jobs_diagnostics/memory_counter.cpp) emits
phase, input size, calls, cumulative requested bytes, simultaneous peak, live
bytes at window close and elapsed microseconds. Every measured cohort returned
to zero live bytes with matching frees after its owners retired. Previously
allocated inputs and storage transferred from earlier phases retain their
original attribution. The first catalog and editor accessors initialize
process-lifetime empty fallbacks outside the measured operations.

These observations exclude private DLL allocations, allocator overhead,
worker stacks, process commit and resident memory. The generated protocol
probe uses a separate accounting method described below.

## Catalog, package and cipher

The [asset probe](../benchmarks/host_memory/assets.cpp) copies a catalog draft
into compilation. Each localization root borrows the same 4,096-byte extent.
The writer receives 32 or 256 KiB of logical input. The plain and compressed
runs use repeated byte 42. A third run replaces the extent with the low byte
of successive MT19937 outputs seeded with 116. This exercises fallback to
plain storage. Canonical verification runs after each measured write.

| Phase | Peak B at 8 roots | Peak B at 64 | Live B at 64 | Calls at 64 | µs at 64 (min–max) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Compile | 3,232 | 25,223 | 16,999 | 197 | 31.8 (27.3–32.9) |
| Resolve all roots | 0 | 0 | 0 | 0 | 3.2 (3.1–3.3) |
| Plain | 54,164 | 404,656 | 361,814 | 615 | 1,322.1 (1,294.6–1,346.4) |
| Zstd | 8,140 | 57,677 | 13,619 | 680 | 2,279.4 (1,148.1–2,575.3) |
| Zstd fallback | 54,164 | 404,656 | 361,814 | 616 | 3,812.9 (3,693.3–3,923.7) |
| Reject final stale revision | 1,000 | 6,824 | 0 | 196 | 56.6 (31.3–62.7) |

The output rows give root count, manifest bytes and total physical bytes.
At 64 roots the manifest occupies 11,416 bytes. The complete plain package
occupies 361,680 bytes. Compression reduces that to 13,524 bytes on repeated
data. Fallback restores the full plain size and peak, with 1,202,958 cumulative
bytes requested versus 1,198,745 for plain. Size the general path for fallback.
The fixed order and synthetic data preclude a general timing claim.

For `asset_crypto`, the probe obtains a fresh salt per synthetic key setup.
The observed C++ cipher object takes one 36-byte allocation. In-place seal
and open restore every byte of the preallocated 4 and 64 KiB extents with
zero additional observed C++ calls. The first setup took 157.5 µs versus
3.2 µs for the second. The round trips took 19.9 and 14.7 µs. Provider
initialization and OpenSSL internal storage are outside the byte census.
The existing provider budget still applies.

## Application bootstrap

The [bootstrap probe](../benchmarks/host_memory/bootstrap.cpp) measures
`run_application` through shutdown. Each accepted call creates two workers,
initializes a session and joins the workers. Invalid arguments produce the
expected usage log and status 2 before scheduler creation.

| Path | Calls | Requested B | Peak B | Live B | µs (min–max) |
| --- | ---: | ---: | ---: | ---: | ---: |
| First game | 30 | 331,908 | 331,266 | 0 | 949.9 (938.1–985.1) |
| Repeated game | 30 | 331,908 | 331,266 | 0 | 255.0 (231.9–358.9) |
| Editor | 30 | 331,910 | 331,266 | 0 | 233.1 (180.9–280.8) |
| Invalid arguments | 7 | 328,742 | 328,710 | 0 | 100.0 (91.6–112.9) |
| Idle logger, 4,096 slots | 3 | 328,216 | 328,216 | 328,216 | 33.7 (24.5–37.4) |
| Idle logger, 64 slots | 3 | 5,656 | 5,656 | 5,656 | 15.7 (13.1–20.8) |

The bootstrap constructs its logger before validating arguments. The isolated
logger comparison accounts for the large common reservation. Changing only
the queue capacity costs 80 bytes per slot. Both queues release storage on
destruction. Idle measurements cannot establish an acceptable overflow rate.

Repeating the bootstrap in five fresh Release processes with
`ATLAS_PROFILING=on` produced the same calls and bytes for all four entry
paths. Median first and repeated game times were 1,053.9 and 397.9 µs.
Logging stayed enabled in both configurations. These short runs include
thread startup and scheduling variation. They exclude interactive rendering.

## Editor history

The [history probe](../benchmarks/host_memory/history.cpp) opens one screen,
publishes a valid graph and applies 64 position edits. Both history limits
produce 2,816 calls and 188,288 cumulative bytes during edits. The current
revision plus retained undo snapshots explain the difference in live bytes.

| Undo limit | Open live B | Edit peak B | Edit live B | Edit µs (min–max) | Undo and redo µs |
| --- | ---: | ---: | ---: | ---: | ---: |
| 2 | 328 | 2,824 | 1,872 | 247.0 (232.5–438.2) | 0.2 |
| 32 | 1,768 | 21,544 | 20,592 | 278.9 (231.7–306.1) | 0.9 |

Each extra history slot accounts for 48 bytes at open and 624 retained
bytes per additional revision for this document. Traversing both directions
allocates nothing and restores the exact revision. A stale publication fails.
Compiling a missing screen reference peaks at 336 bytes and releases all six
requests while preserving the last successful publication (552 bytes).

## Preview session messages

The [handshake probe](../benchmarks/host_memory/handshake.cpp) uses Protobuf
`SpaceUsedLong()` for estimated message ownership. It runs without replacement
allocation operators so the executable and Protobuf DLL share the normal
allocation contract. The caller owns a separate wire buffer.

| Identity B | Wire B | Parsed B | After Clear B | 64 warm parses µs (min–max) |
| --- | ---: | ---: | ---: | ---: |
| 64 | 68 | 152 | 152 | 2.2 (2.1–2.4) |
| 4,096 | 4,101 | 4,184 | 4,184 | 13.6 (13.1–14.7) |

Clearing the message retains capacity. Reusing the destination preserves
its measured footprint and decoded values. A truncated frame fails to parse.
This API cannot count temporary allocations or measure gRPC transport.

## Regression checks

The smoke tests enforce the following peak allowances in bytes on Windows
x64 Release with unchecked iterators. Headroom covers the observed sizes and
modest implementation variation. Rebaseline both sizes when changing a workload.

- For N roots, compilation allows 512N, plain and fallback 8,500N, compressed
  2,048 + 1,152N and stale rejection 160N. Cipher setup allows 128.
- Entry paths allow 409,600. Idle logger construction allows 2,048 + 96
  per queue slot.
- For H undo slots, opening allows 500 + 60H and edits 2,048 + 768H.
  Publication allows 768 and failed compilation 512.
- All configurations check lifetime balance, allocation-free typed lookups,
  in-place cipher operations and history traversal. Protocol estimates must
  stay within the identity length plus 256 bytes and remain stable on reuse.
