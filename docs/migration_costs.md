# Release cost comparison after the C++ migration

## Decision

Resume work within the existing viewport and in-process preview contracts.
Keep serial UI preparation as the default. All six serial scenarios stayed
within the [local p95 references](ui_frames.md) of 25 µs for the menu and
2,500 µs for dense previews. **Dense PMR peak exceeded 5 MiB by 32,245 bytes.**
Do not raise the reference or expand the dense working set on this evidence.

- [UI workload validation](https://github.com/ocarizr/atlas-ui/issues/81)
  and [memory accounting](https://github.com/ocarizr/atlas-ui/issues/116)
  should reproduce the dense peak, identify the growing buffers and bring
  the peak within 5 MiB or document a justified replacement budget before
  increasing scene density. Include representative authored content.
- [Scheduler policy](https://github.com/ocarizr/atlas-ui/issues/36) needs
  repeated tail measurements before enabling parallel preparation by default.
  At four workers under stream load, the candidate menu p95 reached 27.8 µs
  against 18.0 µs serial. Without load, candidate resize p95 reached 2,462.5 µs
  against 2,120.3 µs serial.
- [Hardware rendering](https://github.com/ocarizr/atlas-ui/issues/57)
  needs device measurements through presentation. CPU preparation and WARP
  correctness tests provide no hardware frame-time guarantee.

## Measurement

Compared [b3a6134](https://github.com/ocarizr/atlas-ui/commit/b3a6134)
with [a11cbd1](https://github.com/ocarizr/atlas-ui/commit/a11cbd1) on the
same Windows x64 Core Ultra 7 265KF, 20 hardware threads, MSVC 19.44.35229.0
and Windows SDK 10.0.26100.0. Each source archive used a separate Ninja
Release tree and the same installed vcpkg prefix. The manifests changed
from spdlog to libyaml. The interval also includes scheduler, error handling,
allocation and benchmark changes. These results cannot isolate a compiler flag.

From an initialized [Windows shell](windows_development.md), configure
each revision in its own checkout with its pinned dependencies.

```powershell
cmake -S . -B build/cost -G Ninja -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release `
    "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
    "-DATLAS_COMPONENTS=ui-content;jobs-benchmark" -DATLAS_BUILD_WINDOWS_INTEGRATION=ON `
    -DATLAS_PROFILING=off -DBUILD_TESTING=OFF -DATLAS_BUILD_BENCHMARKS=ON
cmake --build build/cost --target atlas_ui_readiness_benchmark atlas_jobs_benchmark
$jobs = "./build/cost/benchmarks/jobs/atlas_jobs_benchmark.exe"
$ui = "./build/cost/benchmarks/ui_content/atlas_ui_readiness_benchmark.exe"
foreach ($workers in 1,4) {
    & $jobs --size 16384 --grain 512 --rounds 24 --workers $workers --repetitions 100 --seed 42
    $options = @()
    if ($workers -eq 1) { $options += "--workers=1" }
    & $ui @options
    & $ui --load @options
}
```

Pair each invocation with its counterpart on the other revision. Run three
pairs in old/new, new/old, old/new order with builds stopped. Keep all 100
samples per process, case and policy. Tables show the median of three
process-level nearest-rank **p50 / p95 / p99 in µs**. Three pairs describe
this host only. For example, the four-worker loaded drawer p95 rose from
1,037.1 to 1,387.5 µs while the unloaded value fell.

## Serial UI frame time

The 1,920 × 1,080 probe uses a 27-node menu and 2,329-node previews, five
warm-up frames and three policies per case. The worker count configures
the scheduler even when the UI stays serial. Load adds concurrent streamer
reads. Timing covers owner dispatch through paint packet replacement.
It excludes startup, shaping, GPU upload and presentation.

| Workers | Load | Case | b3a6134 | a11cbd1 |
| ---: | --- | --- | ---: | ---: |
| 1 | Off | Menu | 11.8 / 12.3 / 18.3 | 11.7 / 12.1 / 16.4 |
| 1 | Off | Idle preview | 1539.4 / 1981.9 / 2215.5 | 1631.4 / 2006.9 / 2193.3 |
| 1 | Off | Resize | 1502.8 / 2164.3 / 2484.1 | 1425.3 / 2131.2 / 2354.6 |
| 1 | Off | Glow | 928.7 / 1268.7 / 1486.5 | 917.4 / 1266.2 / 1545.3 |
| 1 | Off | Drawer | 931.5 / 1316.2 / 1598.1 | 862.9 / 1170.5 / 1453.3 |
| 1 | Off | Reflow | 1184.0 / 1604.1 / 1808.6 | 1179.6 / 1796.6 / 1936.3 |
| 1 | On | Menu | 11.5 / 16.6 / 49.1 | 13.6 / 19.5 / 34.0 |
| 1 | On | Idle preview | 1863.0 / 2227.9 / 2381.0 | 1875.8 / 2232.8 / 2325.1 |
| 1 | On | Resize | 1224.5 / 2069.6 / 2211.5 | 1329.3 / 2076.5 / 2225.7 |
| 1 | On | Glow | 857.1 / 1435.0 / 1596.3 | 873.0 / 1071.5 / 1421.8 |
| 1 | On | Drawer | 850.2 / 1231.6 / 1649.7 | 867.7 / 1256.5 / 1584.4 |
| 1 | On | Reflow | 1088.6 / 1786.0 / 2020.1 | 1145.3 / 1373.6 / 1722.6 |
| 4 | Off | Menu | 14.4 / 14.8 / 20.3 | 14.3 / 15.7 / 20.3 |
| 4 | Off | Idle preview | 1553.3 / 1959.7 / 2072.4 | 1608.8 / 1969.1 / 2300.9 |
| 4 | Off | Resize | 1265.5 / 2052.6 / 2182.2 | 1419.4 / 2120.3 / 2387.3 |
| 4 | Off | Glow | 869.5 / 1310.5 / 1449.6 | 852.8 / 1348.8 / 1576.1 |
| 4 | Off | Drawer | 988.9 / 1414.6 / 1550.2 | 924.9 / 1265.4 / 1629.0 |
| 4 | Off | Reflow | 1160.6 / 1618.0 / 1882.6 | 1122.4 / 1775.8 / 1997.5 |
| 4 | On | Menu | 11.9 / 22.6 / 49.7 | 11.9 / 18.0 / 38.2 |
| 4 | On | Idle preview | 1802.6 / 2203.3 / 2348.0 | 1845.0 / 2213.5 / 2407.7 |
| 4 | On | Resize | 1269.4 / 1932.0 / 2192.5 | 1323.8 / 2103.6 / 2311.1 |
| 4 | On | Glow | 870.0 / 1383.2 / 1612.4 | 934.4 / 1579.3 / 1788.9 |
| 4 | On | Drawer | 831.7 / 1037.1 / 1344.5 | 871.5 / 1387.5 / 1682.6 |
| 4 | On | Reflow | 1066.1 / 1397.4 / 1884.2 | 1169.2 / 1613.7 / 1935.3 |

Each revision compared ticks, geometry and painter order against its own
serial reference, ignoring session identity. All 43,200 measured frames
completed. Each load case performed reads, peaked at 256 KiB or less and
ended with zero resident read bytes.

## Storage and jobs

| Bytes | b3a6134 | a11cbd1 |
| --- | ---: | ---: |
| Jobs executable / raw PE `.rdata` | 236,544 / 52,224 | 204,800 / 37,376 |
| UI executable / raw PE `.rdata` | 1,655,808 / 360,960 | 1,591,296 / 297,472 |
| UI executable plus adjacent DLLs | 8,420,864 | 7,951,872 |
| Serial menu PMR retained / peak | 372,205 / 400,757 | 372,277 / 401,045 |
| Serial dense PMR retained / peak | 2,975,773 / 5,238,005 | 2,994,261 / 5,275,125 |

The UI directory now includes the allocation runtime DLL. File sizes exclude
symbols. PMR figures cover the injected resource during a separate memory
pass. Retained bytes belong to a live instance. The probe verifies release
after destruction. Dense serial PMR call counts stayed at 25 for idle, 48 for
resize, 28 for glow and drawer, and 51 for reflow. An isolated allocation
trace showed two dense request sizes growing by 18,632 bytes each, exactly
eight bytes per node. Their combined increase matches the peak delta.
The probe does not measure process RSS.

| Workers | Interval | b3a6134 | a11cbd1 |
| ---: | --- | ---: | ---: |
| 1 | Parallel workload | 1091.4 / 1194.7 / 1211.4 | 753.8 / 1152.5 / 1187.7 |
| 4 | Parallel workload | 336.2 / 433.8 / 486.6 | 313.5 / 429.7 / 481.8 |
| 1 | Submission to start | 49.6 / 597.8 / 748.6 | 40.7 / 954.6 / 1130.8 |
| 4 | Submission to start | 31.3 / 196.6 / 521.0 | 9.8 / 167.0 / 361.9 |

Submission to start includes dependency waits in a separate 68-task trace.
The one-worker tail grew even as the workload median fell. Every trace
reported zero dropped and pending tasks. All jobs runs produced checksum
`16387772488472017112`.

The jobs allocation pass reported 370 calls requesting 68,480 bytes before
and 402 requesting 193,536 bytes after. Both traces reserved 32 × 4,096
scratch bytes. A separate call-size census found 32 additional 4,096-byte
requests visible through the new [aligned allocation path](../libs/jobs/src/scratch_resource.cpp).
Other request sizes fell by 6,016 bytes in total. Compare scratch reservations
directly before drawing conclusions about working memory from global counters.
