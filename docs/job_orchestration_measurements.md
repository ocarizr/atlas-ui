# Orchestration cost measurements

Historical report: mechanisms, timings and validation counts below describe the
recorded revisions, not necessarily the current implementation. See the
[final scheduler report](job_scheduler_revision_measurements.md) for the later
changes, measured gains, accepted limitations and completion of #34, #35, #39,
#42, #43 and #46. The original performance shortfalls remain documented.

The [binding and ownership changes](job_orchestration.md) reduce allocation
requests and some task-wave latency. They do **not** satisfy the unchanged
[consumer acceptance gate](job_consumer_acceptance.md). Some P99 observations
regress; both the initial matrix and a separate follow-up are retained below.

## Method and provenance

Reference source: `970fdddf92b710a41a28f7527c16669a6dc3e6bf`.
Candidate source: `bb0703a74747abccfd89989e58c1001e9784a188`, including
`392b45b1de5da48f7d8a53881f872e806cd9f55d`. Benchmark source is unchanged.
Main collection began 2026-12-05 22:58:56 UTC; the follow-up began
2026-12-06 00:43:14 UTC. Core Ultra 7 265KF, 20 logical threads, RTX 5070 Ti,
Windows x64 10.0.26300, Balanced power, no pinned affinity. MSVC 19.44.35229.0,
CMake 3.31.6, Release and pinned prepared dependencies. Access checking, trace
capture and profiling compilation were disabled for primary timings.

| Executable | Reference SHA-256 | Candidate SHA-256 |
| --- | --- | --- |
| Jobs | `2e7a3072d95f34ebffac9d2641d19cc7cef07776ec06517dca2d4697c06b8b1d` | `647d1cfc461c7c632c9a14c341c7afc6972e9f27c8a072db7d24a526e8887418` |
| UI | `757f8a7a407f6857e4524d89d426d30caee6c785a3c8596d35db79f7d6db2ef1` | `3351fda49a7b789754f468906334eb9b5db2fec61281de5545324e741f582e40` |
| Renderer | `aeb25c484c619e78bc5c8f91ba036e38566584274621bf2be57334c10b2f6080` | `5bb5f6844320ac4b54e0a6a91394d604dddf63f36126e7bde219603825d351c8` |

Three complete process pairs ran reference/candidate, candidate/reference,
reference/candidate, with builds and tests stopped. Each jobs process retained
100 waves for all 24 topology/worker/producer/work combinations after three
warmups. Each producer submits 128 useful bodies; callback cases also register
128 origin-affine callbacks. Timing includes completion, idle and handle cleanup;
allocation censuses run separately. Results, callback counts and admission totals
are verified outside timing. Zero arithmetic rounds still write checked output.

Each UI/native renderer process retained 100 samples per case/policy, with
rotating policy order and exact output/readback checks. Both UI worker counts
and all native cases ran quiet and loaded. Loaded runs use the same 4 MiB loose
file, rotating 256 KiB warm reads and urgent ready jobs described in the consumer
report; waiting and I/O remain outside CPU workers. Loaded output was drained
with zero resident bytes and at most 262,144 peak resident bytes.

Raw XML, consumer samples and binary provenance are retained outside tracked
source. Reproduce using the same reference/candidate builds and
`atlas_jobs_benchmark --task-storage-study`, UI readiness with and without
`--load` and `--workers=1`, and renderer `--policy` / `--policy-load`.
See the consumer report for build components and prepared dependencies.

Times below are microseconds, medians of run-level nearest-rank P50/P95/P99.
Ratios are candidate/reference within each paired process run, then median
(minimum-maximum). They are not ratios of displayed medians, pooled percentiles
or confidence intervals. Lower is better. P99 has only 100 samples per run;
OS scheduling, core placement and GPU/driver variability remain uncontrolled.

## Allocation census

Counts and requested bytes per one-producer wave were identical across worker
counts, arithmetic rounds and all three main processes. Four producers multiply
these totals by four. These count C++ allocation requests, not live memory,
native/GPU allocations or retained scheduler RSS.

| Topology | Reference requests | Candidate requests | Reduction | Reference bytes | Candidate bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| roots | 1,280 | 768 | 40.0% | 173,056 | 144,384 |
| chain | 1,534 | 1,276 | 16.8% | 186,264 | 175,880 |
| callbacks | 2,944 | 2,176 | 26.1% | 362,496 | 325,632 |

## Complete task-wave matrix

W/P are workers/producers; R is arithmetic rounds. Each time cell is P50/P95/P99;
each ratio cell preserves the paired range for each percentile.

| Topology W/P/R | Reference us | Candidate us | P50 / P95 / P99 ratio (range) |
| --- | ---: | ---: | --- |
| roots 1/1/0 | 242.4/290.5/347.7 | 210.9/232.1/286.6 | 0.861 (0.858-0.944) / 0.849 (0.793-0.852) / 0.982 (0.718-1.433) |
| chain 1/1/0 | 271.7/315.9/375.9 | 249.9/297.6/348.4 | 0.957 (0.915-0.983) / 0.931 (0.922-0.942) / 0.934 (0.832-0.981) |
| callbacks 1/1/0 | 496.8/567.0/681.1 | 461.0/520.4/641.3 | 0.928 (0.920-0.942) / 0.918 (0.901-0.993) / 0.942 (0.590-1.144) |
| roots 1/1/128 | 239.8/281.3/333.2 | 198.1/238.2/301.0 | 0.819 (0.786-0.892) / 0.904 (0.795-1.002) / 1.091 (0.598-1.218) |
| chain 1/1/128 | 276.1/303.7/341.5 | 260.8/317.5/420.1 | 0.945 (0.927-1.085) / 1.152 (0.901-1.190) / 1.230 (1.158-1.266) |
| callbacks 1/1/128 | 502.6/624.2/693.0 | 470.5/555.0/663.0 | 0.952 (0.887-0.979) / 0.879 (0.847-1.047) / 1.126 (0.796-1.166) |
| roots 1/4/0 | 898.9/1104.9/1340.9 | 812.7/976.4/1086.9 | 0.904 (0.891-1.010) / 0.875 (0.864-0.884) / 0.850 (0.796-1.004) |
| chain 1/4/0 | 889.1/1066.2/1552.8 | 881.8/988.1/1121.3 | 0.980 (0.923-1.016) / 0.938 (0.889-0.939) / 0.722 (0.592-0.997) |
| callbacks 1/4/0 | 1713.9/1970.3/2032.9 | 1636.0/1869.3/2026.9 | 0.955 (0.922-1.082) / 0.941 (0.934-1.037) / 0.975 (0.936-1.008) |
| roots 1/4/128 | 951.6/1235.0/1377.4 | 868.2/1061.8/1186.9 | 0.912 (0.805-0.945) / 0.860 (0.786-1.003) / 0.848 (0.779-1.130) |
| chain 1/4/128 | 1046.0/1290.9/1350.5 | 918.1/1092.1/1239.3 | 0.878 (0.799-1.050) / 0.846 (0.801-1.097) / 0.853 (0.843-1.058) |
| callbacks 1/4/128 | 1761.8/2025.1/2159.9 | 1723.2/2109.2/2642.2 | 1.004 (0.954-1.022) / 1.058 (0.963-1.151) / 1.139 (1.060-1.262) |
| roots 4/1/0 | 320.3/391.9/410.4 | 285.5/335.5/410.9 | 0.884 (0.836-1.045) / 0.856 (0.788-1.084) / 1.054 (0.730-1.115) |
| chain 4/1/0 | 399.5/486.5/610.6 | 381.3/460.5/543.5 | 0.954 (0.903-1.004) / 0.947 (0.831-1.043) / 0.890 (0.740-1.106) |
| callbacks 4/1/0 | 639.4/673.6/747.4 | 615.4/698.4/725.2 | 0.962 (0.931-1.023) / 1.037 (0.965-1.093) / 1.045 (0.889-1.213) |
| roots 4/1/128 | 303.2/362.0/388.3 | 280.7/347.3/452.6 | 0.926 (0.837-0.983) / 0.959 (0.812-1.026) / 0.974 (0.838-1.213) |
| chain 4/1/128 | 405.0/457.8/500.1 | 383.9/443.4/509.1 | 0.943 (0.911-1.021) / 0.966 (0.954-1.005) / 1.027 (0.783-1.031) |
| callbacks 4/1/128 | 649.8/739.6/790.8 | 599.8/657.8/714.7 | 0.923 (0.911-0.939) / 0.923 (0.880-0.927) / 0.898 (0.884-0.911) |
| roots 4/4/0 | 959.5/1121.5/1349.1 | 871.9/1020.0/1085.4 | 0.901 (0.893-0.952) / 0.877 (0.869-0.969) / 0.805 (0.742-1.055) |
| chain 4/4/0 | 1091.3/1283.3/1306.4 | 1085.6/1218.0/1456.5 | 0.965 (0.941-1.093) / 0.948 (0.946-1.103) / 1.023 (0.985-1.267) |
| callbacks 4/4/0 | 1961.1/2189.2/2376.5 | 1899.8/2128.3/2193.6 | 0.957 (0.951-0.982) / 0.956 (0.946-1.030) / 0.948 (0.923-0.997) |
| roots 4/4/128 | 1019.4/1169.4/1276.9 | 906.9/1072.3/1265.8 | 0.890 (0.856-0.890) / 0.922 (0.880-0.928) / 0.991 (0.885-1.310) |
| chain 4/4/128 | 1142.0/1306.1/1533.5 | 1055.0/1309.7/1535.8 | 0.921 (0.901-0.956) / 1.041 (0.904-1.045) / 1.009 (0.901-1.045) |
| callbacks 4/4/128 | 1917.2/2186.7/2331.7 | 1874.5/2090.1/2238.8 | 0.973 (0.965-0.992) / 0.986 (0.956-0.986) / 0.961 (0.951-0.974) |

Independent roots remove 40% of requests. For four workers/four producers,
zero-round roots improve paired P50 by 9.9% and P95 by 12.3%; 128-round roots
improve P50 by 11.0% and P95 by 7.8%. This is a task-wave result, not a frame
speedup. One-worker/one-producer 128-round chains regress P99 by 23.0%
(15.8-26.6%); one-worker/four-producer 128-round callbacks regress P99 by 13.9%
(6.0-26.2%). Allocation savings alone cannot establish a tail-latency improvement.

## Consumer matrix

These compare the same forced policy before/after the implementation. UI names
resize/reflow denote `resize_preview`/`layout_reflow`; chunks is the UI probe's
`candidate` label. Native rows show workers/draws/passes. Serial controls are
included because end-to-end variation is material. The renderer serial plan
differs from the worker command-list plan, as described in the consumer report.

| Case / policy | Reference us P50/P95/P99 | Candidate us P50/P95/P99 | Paired P50 / P95 / P99 ratio (range) |
| --- | ---: | ---: | --- |
| ui-quiet-w1 resize serial | 1202.5/1811.7/2185.6 | 1224.8/1960.1/2201.3 | 0.949 (0.945-1.019) / 0.962 (0.897-1.124) / 1.007 (0.898-1.263) |
| ui-quiet-w1 resize single_task | 1459.7/2177.8/2487.9 | 1469.1/2270.9/2882.0 | 0.964 (0.939-1.017) / 0.930 (0.909-1.048) / 1.049 (0.915-1.184) |
| ui-quiet-w1 resize chunks | 1555.3/2173.1/2362.9 | 1377.2/2244.2/2589.1 | 0.912 (0.793-1.004) / 0.949 (0.902-1.045) / 1.096 (0.906-1.133) |
| ui-quiet-w1 reflow serial | 999.3/1610.9/1831.9 | 1018.2/1597.5/1693.3 | 0.993 (0.961-1.039) / 0.992 (0.952-1.200) / 0.918 (0.900-1.359) |
| ui-quiet-w1 reflow single_task | 1203.7/1762.8/2053.2 | 1162.3/1672.8/1915.5 | 0.993 (0.912-1.051) / 0.983 (0.777-1.020) / 1.032 (0.831-1.071) |
| ui-quiet-w1 reflow chunks | 1171.4/1732.8/1939.0 | 1226.5/1741.8/1939.7 | 1.015 (0.919-1.090) / 1.022 (0.867-1.064) / 1.000 (0.966-1.115) |
| ui-loaded-w1 resize serial | 1158.8/1901.9/1984.6 | 1213.3/1781.1/1947.5 | 1.009 (0.956-1.047) / 0.963 (0.936-0.979) / 0.935 (0.907-1.040) |
| ui-loaded-w1 resize single_task | 1284.9/2027.3/2184.2 | 1314.9/1989.3/2314.3 | 1.026 (0.988-1.088) / 0.982 (0.966-1.052) / 1.072 (0.976-1.106) |
| ui-loaded-w1 resize chunks | 1339.6/2005.6/2287.5 | 1387.0/1985.6/2204.1 | 1.033 (0.997-1.051) / 0.990 (0.932-1.042) / 1.059 (0.952-1.078) |
| ui-loaded-w1 reflow serial | 988.2/1449.5/1784.3 | 978.5/1280.1/1592.0 | 0.981 (0.980-0.996) / 0.883 (0.752-1.154) / 0.892 (0.752-0.967) |
| ui-loaded-w1 reflow single_task | 1075.1/1512.0/1859.6 | 1065.8/1405.3/1863.5 | 0.992 (0.961-1.002) / 0.929 (0.860-1.147) / 1.037 (0.950-1.077) |
| ui-loaded-w1 reflow chunks | 1120.1/1654.5/2236.1 | 1126.3/1656.3/1932.0 | 1.002 (0.977-1.006) / 1.001 (0.898-1.142) / 0.881 (0.813-0.991) |
| ui-quiet-w4 resize serial | 1266.2/2004.5/2275.1 | 1329.7/1920.6/2349.7 | 1.160 (0.925-1.198) / 0.968 (0.923-1.033) / 0.989 (0.939-1.033) |
| ui-quiet-w4 resize single_task | 1589.1/2363.4/2536.4 | 1598.8/2299.1/2460.5 | 0.984 (0.955-1.180) / 0.951 (0.905-1.138) / 0.968 (0.876-1.079) |
| ui-quiet-w4 resize chunks | 1548.0/2374.9/2947.5 | 1662.4/2231.6/2422.7 | 1.060 (1.041-1.081) / 0.916 (0.907-1.048) / 0.818 (0.756-1.105) |
| ui-quiet-w4 reflow serial | 1081.2/1452.3/1814.6 | 1009.4/1477.7/1748.9 | 0.955 (0.930-0.996) / 1.137 (0.889-1.152) / 1.023 (0.792-1.054) |
| ui-quiet-w4 reflow single_task | 1317.2/1846.1/1982.0 | 1316.7/1810.9/2066.0 | 1.058 (0.962-1.109) / 0.974 (0.952-1.089) / 0.961 (0.938-1.083) |
| ui-quiet-w4 reflow chunks | 1336.6/1803.0/1978.3 | 1324.5/1852.0/2136.2 | 0.970 (0.959-1.018) / 1.027 (1.001-1.032) / 1.087 (1.006-1.158) |
| ui-loaded-w4 resize serial | 1156.0/1868.5/1952.1 | 1151.5/1839.7/1945.0 | 1.009 (0.996-1.010) / 0.992 (0.932-1.025) / 1.001 (0.922-1.065) |
| ui-loaded-w4 resize single_task | 1329.2/1985.0/2262.1 | 1347.8/1978.6/2092.0 | 1.009 (1.004-1.115) / 1.008 (0.968-1.017) / 0.905 (0.722-1.095) |
| ui-loaded-w4 resize chunks | 1278.5/2040.3/2207.5 | 1306.7/1967.8/2121.8 | 1.024 (0.982-1.056) / 0.962 (0.913-0.987) / 0.897 (0.871-1.010) |
| ui-loaded-w4 reflow serial | 997.9/1600.3/1841.3 | 1005.0/1533.7/1827.8 | 0.985 (0.984-1.042) / 0.941 (0.805-1.074) / 0.977 (0.964-0.993) |
| ui-loaded-w4 reflow single_task | 1122.4/1660.6/1850.5 | 1107.2/1493.5/1817.9 | 0.986 (0.971-1.001) / 0.891 (0.883-1.146) / 0.960 (0.870-1.112) |
| ui-loaded-w4 reflow chunks | 1096.8/1462.7/1960.5 | 1105.1/1677.4/1912.3 | 1.008 (0.984-1.026) / 1.147 (0.980-1.188) / 0.975 (0.927-1.022) |
| renderer-quiet w4/d4096/p1 serial | 496.4/541.7/578.7 | 491.9/550.3/570.0 | 0.997 (0.991-0.997) / 0.986 (0.980-1.037) / 0.987 (0.925-1.006) |
| renderer-quiet w4/d4096/p1 single_task | 570.9/637.1/703.4 | 538.4/593.1/681.5 | 0.970 (0.943-0.991) / 0.959 (0.903-0.981) / 0.887 (0.826-1.178) |
| renderer-quiet w4/d4096/p1 chunks | 534.5/580.3/611.8 | 528.0/596.0/661.6 | 0.993 (0.961-0.998) / 1.001 (0.973-1.027) / 1.078 (1.021-1.081) |
| renderer-quiet w4/d16384/p8 serial | 2139.8/2282.3/2396.0 | 2134.0/2303.2/2545.7 | 0.991 (0.982-1.012) / 0.989 (0.980-1.026) / 1.063 (1.030-1.323) |
| renderer-quiet w4/d16384/p8 single_task | 2214.5/2427.4/2906.6 | 2202.4/2432.2/3541.0 | 1.005 (0.972-1.011) / 1.008 (0.978-1.075) / 1.109 (0.985-1.317) |
| renderer-quiet w4/d16384/p8 chunks | 2156.4/2331.9/2402.5 | 2179.8/2452.3/2993.3 | 1.019 (0.990-1.033) / 1.036 (1.007-1.059) / 1.190 (1.146-1.300) |
| renderer-loaded w4/d4096/p1 serial | 525.2/579.6/635.1 | 514.4/565.0/619.3 | 0.985 (0.979-1.000) / 0.963 (0.957-0.991) / 0.975 (0.927-1.131) |
| renderer-loaded w4/d4096/p1 single_task | 585.6/643.1/723.0 | 582.8/642.1/695.5 | 0.992 (0.981-1.006) / 0.992 (0.954-1.028) / 0.962 (0.620-1.007) |
| renderer-loaded w4/d4096/p1 chunks | 542.5/613.6/732.9 | 538.0/599.6/687.3 | 0.992 (0.959-1.001) / 0.977 (0.951-0.993) / 0.938 (0.736-0.946) |
| renderer-loaded w4/d16384/p8 serial | 2122.9/2277.6/2431.2 | 2098.8/2281.3/2381.7 | 0.997 (0.977-0.997) / 0.998 (0.987-1.024) / 0.960 (0.950-1.098) |
| renderer-loaded w4/d16384/p8 single_task | 2204.8/2379.5/2532.2 | 2208.7/2375.0/2613.3 | 1.005 (0.975-1.017) / 1.011 (0.989-1.020) / 1.074 (1.008-1.165) |
| renderer-loaded w4/d16384/p8 chunks | 2069.0/2235.5/2304.9 | 2059.1/2327.6/2666.3 | 0.990 (0.978-1.021) / 1.036 (1.033-1.047) / 1.148 (0.976-1.157) |

The quiet four-worker 16,384-draw chunks path has a P99 ratio of 1.190
(1.146-1.300); the loaded path has 1.148 (0.976-1.157). Quiet UI resize chunks
improve P95 but regress P50; loaded reflow chunks regress median paired P95.
There is no consistent end-to-end consumer improvement. The cause of the tail
regressions has not been isolated; serial-control movement does not prove they
are measurement noise or excuse them.

## Follow-up of tail regressions

Without changing source or binaries, six further pairs alternated process order
equally (three reference-first, three candidate-first). They repeated the full
task-storage and quiet/loaded native policy probes, without UI processes.
This checks repeatability of the identified tails; it does not replace the
main matrix or repeat until a passing result. All six pairs are included.

| Case / policy | Reference us P50/P95/P99 | Candidate us P50/P95/P99 | Paired P50 / P95 / P99 ratio (range) |
| --- | ---: | ---: | --- |
| roots 4/4/0 | 943.4/1088.2/1155.6 | 851.5/1003.1/1212.5 | 0.891 (0.875-0.996) / 0.920 (0.868-0.979) / 1.002 (0.930-1.142) |
| roots 4/4/128 | 985.1/1161.8/1422.9 | 888.8/1030.2/1222.7 | 0.900 (0.826-0.984) / 0.881 (0.795-0.996) / 0.914 (0.605-1.064) |
| chain 1/1/128 | 270.4/309.8/357.8 | 247.8/291.0/411.3 | 0.929 (0.860-1.036) / 0.928 (0.850-1.461) / 1.140 (0.803-1.628) |
| callbacks 1/4/128 | 1824.6/2167.7/2507.6 | 1753.0/1986.0/2169.8 | 0.941 (0.860-1.046) / 0.912 (0.825-0.996) / 0.839 (0.703-1.184) |
| renderer-quiet w4/d4096/p1 chunks | 529.3/573.9/611.2 | 529.0/602.4/658.6 | 1.008 (0.964-1.018) / 1.048 (0.944-1.082) / 1.074 (0.984-1.544) |
| renderer-quiet w4/d16384/p8 serial | 2114.9/2241.7/2343.6 | 2115.3/2241.8/2407.8 | 0.998 (0.969-1.048) / 0.990 (0.957-1.046) / 1.015 (0.970-1.301) |
| renderer-quiet w4/d16384/p8 single_task | 2187.6/2335.7/2650.7 | 2184.3/2360.3/2546.6 | 0.997 (0.962-1.029) / 1.015 (0.938-1.051) / 0.944 (0.813-0.981) |
| renderer-quiet w4/d16384/p8 chunks | 2129.8/2313.9/2493.2 | 2123.8/2321.1/2417.6 | 1.003 (0.960-1.020) / 1.001 (0.894-1.042) / 0.956 (0.912-1.023) |
| renderer-loaded w4/d4096/p1 chunks | 542.8/602.8/638.2 | 537.2/590.0/625.0 | 0.990 (0.958-1.009) / 0.949 (0.938-1.034) / 0.984 (0.912-1.064) |
| renderer-loaded w4/d16384/p8 serial | 2080.2/2201.4/2257.7 | 2092.9/2229.8/2285.1 | 1.011 (0.980-1.021) / 1.013 (0.976-1.037) / 1.012 (0.896-1.364) |
| renderer-loaded w4/d16384/p8 single_task | 2164.2/2312.0/2384.9 | 2161.8/2331.4/2434.9 | 1.003 (0.967-1.026) / 1.015 (0.942-1.026) / 1.024 (0.924-1.119) |
| renderer-loaded w4/d16384/p8 chunks | 2038.0/2186.7/2249.3 | 2051.7/2199.7/2311.1 | 1.007 (0.987-1.021) / 1.010 (0.974-1.053) / 1.040 (0.724-1.071) |

The root P50/P95 improvements repeat, while chain P99 remains worse at a median
paired ratio of 1.140 with a wide 0.803-1.628 range. The callback and large quiet
renderer P99 regressions do not repeat in the same direction. This establishes
variation, without isolating its cause or cancelling the initial observations.
The combined evidence supports fewer allocation requests and lower root-wave
overhead; it does not support a general tail-latency improvement.

## Unchanged acceptance comparison

Within the candidate processes, UI single-task/chunks and native chunks/single-task
ratios remain the original policy comparison. The following are paired within
each process, then summarized across the three main runs.

| Four-worker case | P50 / P95 / P99 ratio (range) |
| --- | --- |
| ui-quiet-w4 resize_preview single_task/chunks | 0.953 (0.897-1.015) / 1.034 (0.918-1.069) / 1.018 (0.899-1.054) |
| ui-quiet-w4 layout_reflow single_task/chunks | 0.993 (0.977-1.074) / 1.004 (0.972-1.064) / 0.957 (0.918-0.967) |
| ui-loaded-w4 resize_preview single_task/chunks | 1.032 (1.020-1.134) / 1.009 (1.005-1.041) / 0.986 (0.938-1.123) |
| ui-loaded-w4 layout_reflow single_task/chunks | 1.010 (0.979-1.011) / 0.945 (0.867-1.046) / 0.963 (0.945-0.993) |
| renderer-quiet w4/d16384/p8 chunks/single_task | 0.981 (0.952-0.990) / 0.940 (0.924-1.021) / 0.845 (0.785-1.078) |
| renderer-loaded w4/d16384/p8 chunks/single_task | 0.933 (0.932-0.949) / 0.985 (0.959-0.994) / 0.996 (0.888-1.045) |

Neither consumer meets the simultaneous 10% P50/P95 improvement goals. UI worker
frames still lose to the coordinator reference. Quiet four-worker resize chunks
also exceed the absolute 2.5 ms P95 limit in one run: 2505.2 microseconds. Its
three-run P95 median is 2231.6; the median does not erase that limit violation.
Menu P95 stays below 25 microseconds across both worker counts and load states
(maximum 16.9). Dense requested PMR peak remains 4,779,077 bytes for workers,
below 5 MiB, with zero live PMR after destruction. These are scoped memory checks.

Separate dense UI censuses count 24 C++ requests/3,832 requested bytes for
single-task and 160/23,160 for chunks, versus reference 32/4,248 and 216/26,648.
The coordinator remains 10/1,512. Fewer requests do not establish a proportional
frame-time benefit. No automatic grain/execution default changes are justified;
#46's original speedup targets were not met by this comparison. Further
attribution of joins, queueing and worker handoffs was identified at this stage,
including the remaining chain tail regression. Complete scheduler memory and per-policy urgent/cancellation
latency are not measured here.

## Correctness and tooling validation

The scalar-binding, empty-submission-list and registry-retention checks failed
against the old behavior before implementation. Controlled lifetime tests cover
borrowed inline data after parent success/failure, rejected foreign contexts and
overaligned fallback. Existing dependency, capacity, cancellation, observer,
failure injection, nested join and cleanup checks remain active.

Out-of-tree `cmake --build` and
`ctest --no-tests=error --output-on-failure -j 3` passed all 377 discovered jobs,
benchmark and diagnostics checks in Release and MSVC `/analyze`. Debug ASan
discovered 378: 298 passed and 80 allocation-interceptor cases were intentionally
skipped with checked STL. Consumer Release and Debug ASan each discovered 775:
774 passed, one unsupported filesystem-link capability skipped. These skips
are not passing checks. Windows native LLVM ThreadSanitizer is unavailable;
these results do not prove absence of races.

clang-tidy passed six affected translation units and owned headers across the
two implementation commits. Eleven pytest range/storage/consumer schema checks
passed. Final `pytest` component-contract, impact and format-selection checks
passed all 137 cases after registering this report in the component manifest.
Pinned jobs formatting, repository/documentation checks and diff review
passed. Raw performance checks are separate from correctness tests; ordinary
CI has no wall-time acceptance assertions.
