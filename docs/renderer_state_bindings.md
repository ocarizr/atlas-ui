# Graphics state binding measurements

The Windows pass backend retains graphics bindings inside each exclusive recording
context. It skips redundant native setter calls without sorting draws or changing
resource transitions. Resetting a command list clears all cached state. Changing
the graphics root signature invalidates vertex constants, optional pixel constants
and the texture descriptor table, as required by the
[D3D12 root signature contract](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-a-root-signature).
Changing only the pipeline does not invalidate root arguments. Attachment bindings
are still emitted per section. No public renderer API or statistics contract changes.

## Reproduction

Use the same toolchain, adapter and workload for both revisions:

```powershell
. ./scripts/initialize_toolchain.ps1
cmake --preset windows-msvc '-DATLAS_COMPONENTS=renderer;renderer-jobs'
cmake --build --preset windows-release --target atlas_renderer_benchmark
./build/windows-msvc/benchmarks/renderer/Release/atlas_renderer_benchmark.exe --warp
```

The baseline is commit `f022f22`; the comparison adds the per-context binding cache.
Each row uses the existing recording benchmark: two warmups and seven timed
submissions, reported as median CPU microseconds. Both versions use identical
colored draws, one geometry buffer and a 4 by 4 target. The timed scope includes
validation, resource resolution, command recording, join and queue submission.
Shader compilation, frame construction and explicit GPU waits are excluded.
These are end-to-end CPU submission times, not isolated setter latency or GPU timings.

## Local observations

Measured on 2026-12-04, Windows x64, Visual Studio 2022 Release, Microsoft Basic
Render Driver (WARP), four application workers, debug validation disabled.
The table selects the one-list policy from the full benchmark output.

| Draws | Passes | Before, CPU us | Cached, CPU us | Reduction |
| --- | --- | --- | --- | --- |
| 64 | 1 | 384 | 179.8 | 53.2% |
| 1024 | 1 | 8923.4 | 2968.5 | 66.7% |
| 4096 | 1 | 36754.6 | 14283.2 | 61.1% |
| 16384 | 1 | 147966 | 60180.5 | 59.3% |
| 64 | 8 | 375.5 | 148.9 | 60.3% |
| 1024 | 8 | 9359.3 | 1741.3 | 81.4% |
| 4096 | 8 | 36543.9 | 14799.9 | 59.5% |
| 16384 | 8 | 147589 | 60610.7 | 58.9% |

For four actual recording lists, 16384 draws / one pass decreased from 146781 to
57132.6 us (61.1%); eight passes decreased from 147189 to 59719.2 us (59.4%).
These are single local benchmark runs per revision, repeated after validation with
no concurrent Atlas builds or tests. Host scheduling and WARP's CPU rasterizer
affect these observations. They establish a local reduction, not a stable threshold or
a hardware-adapter/FPS claim. Repeat on an idle target machine before choosing
recording grain or estimating production performance.

The command-sink test drives the same production binding function. For 100
identical draws with pixel constants and a texture table, each of the ten setter
categories is emitted once: 10 calls rather than 1000. For the colored workload,
N identical draws previously issued seven setters per draw plus one topology call
per section; the cache emits eight setters per command list. Barriers, attachment
operations and DrawInstanced calls are outside those counts and remain unchanged.

## Correctness evidence

Native binder tests count each emitted setter, cover individual field changes,
exact constant payloads (including signed zero), optional bindings, root changes
and return to an earlier root, pipeline changes sharing a root, independent contexts
and reset contexts. WARP readback verifies colored / pixel-parameter / colored
root layout transitions across repeated completed-context reuse with debug validation.
Existing renderer and renderer-jobs suites cover textured passes, painter order,
parallel list boundaries, failure/cancellation before execution, unchanged submission
statistics and fence-protected cleanup. Failed recording contexts are discarded;
only successfully submitted, fence-completed lists enter the reuse pool.
