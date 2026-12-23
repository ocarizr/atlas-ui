# Completion-wait notification measurements

Historical report: implementation descriptions, validation counts and acceptance
status below apply to the recorded revisions. The
[final scheduler report](job_scheduler_revision_measurements.md) supersedes this
implementation and records the accepted completion of #34, #35, #39, #42, #43
and #46. Original timing failures remain evidence, not current closure blockers.

This is the preceding sticky-wait-flag comparison. The subsequent
[three-revision report](job_scheduler_revision_measurements.md) records sentinel-free
metadata, targeted coordinator waits, grouped ready publication and the expanded
admission memory/latency evidence for #34 as well as the shared gate.

This comparison did not meet the original [consumer targets](job_consumer_acceptance.md).
The candidate suppresses direct-task completion broadcasts that cannot satisfy
a recorded task wait or the idle predicate. Controlled tests remove seven
unnecessary broadcasts from a joined eight-child scope. This does not establish
the required consumer speedup, a lower profitable grain or a general tail gain.

## Acceptance ownership

| Issue | Delivered evidence | Remaining shared acceptance |
| --- | --- | --- |
| #35 | Repeated UI/native policy matrix, bounded competing streamer load, raw-sample evaluator | Simultaneous agreed gains, profitable useful-work crossover and complete scoped budgets |
| #39 | Causal traces, stage/lock attribution and instrumentation comparisons | Actionable overhead evidence within the shared consumer budgets |
| #42 | Compact binding/dependency storage and repeated allocation/root-wave comparisons | End-to-end targets and underlying crossover, including competing producers |
| #43 | Worker/coordinator separation and targeted direct-task completion signalling | Consumer gains and regression budgets under quiet/loaded competition |
| #46 | Explicit policies, consumer overrides and measured native crossover | Simultaneous P50/P95 gains; sequential fallback alone is insufficient |

This comparison used the original [pre-comparison goals](job_consumer_acceptance.md#pre-comparison-scope-and-targets):
four-worker UI single-task/chunks P50 and P95 ratios at most 0.9 in both resize
and reflow, P99 at most 1.1; dense P95 at most 2.5 ms, menu P95 at most 25 us,
dense peak requested PMR at most 5 MiB. The native large-case chunks/single-task
P50/P95 ratios must both be at most 0.9. These goals are unchanged. No new native
P99 budget or universal timing threshold is invented by this comparison.
Issue closure and integration do not establish that these numeric targets passed.

## Candidate and provenance

The candidate starts from `c8d1bb0ef29c8d8b289082988c735e325455c6a5`.
Reference executables were preserved from the preceding validated `bb0703a`
build, not freshly rebuilt for this experiment. Their hashes match the preceding
orchestration report. Reviewing jobs/UI/renderer-jobs library and benchmark
sources between `bb0703a` and `c8d1bb0` finds only eight removed Doxygen comment
lines; the relevant runtime behavior is equivalent. This is a source comparison,
not a fresh baseline rebuild or proof that compiler layout effects are absent.
The candidate is the completion-wait change delivered alongside this report:
`callback_dispatch.cpp` records a sticky task wait flag under the pool mutex;
`task_completion.cpp` tests registered coordinators and task/idle eligibility;
`task_state.hpp` groups the flag with existing lifecycle flags. Benchmark sources
are unchanged. The flag need not count or unregister waiters because a task
publishes its terminal outcome once. Every waiter on that task can still wake;
mailbox publication, observer retirement and bounded-record retirement retain
their signals. No new clock, label, task identity, queue ordering or priority
policy is introduced. User cleanup remains outside scheduler locks.

The frozen native/test patch SHA-256 was
`86ca10362cb2085df12c79e4c655a8a3d1e68a8b0e40755312e321762db84adf`.
Final collection began 2026-12-06 03:29:51 UTC. Core Ultra 7 265KF, 20 logical
threads, RTX 5070 Ti, Windows x64 10.0.26300, Balanced power, no pinned affinity.
MSVC 19.44.35229.0, CMake 3.31.6, Release and pinned prepared dependencies.
Primary timings disabled access checking, trace capture and profiling compilation.

| Executable | Baseline SHA-256 | Candidate SHA-256 |
| --- | --- | --- |
| Jobs | `647d1cfc461c7c632c9a14c341c7afc6972e9f27c8a072db7d24a526e8887418` | `3d8a06b098c3eed284ed344415f07c22c7e3d7f106a924e4dd8997977512b001` |
| UI | `3351fda49a7b789754f468906334eb9b5db2fec61281de5545324e741f582e40` | `41d29b6f59509f452323b9ee472c49320add937eaf08e33bf180103726e90bc5` |
| Renderer | `5bb5f6844320ac4b54e0a6a91394d604dddf63f36126e7bde219603825d351c8` | `60650b5000e7af10556708b337a364ebe18bc06edab4f0076e4f6863b4550df8` |

Three complete process pairs ran baseline/candidate, candidate/baseline,
baseline/candidate, with builds and tests stopped. Each task-wave process retained
100 samples per topology/worker/producer/work combination after three warmups,
using persistent workers and producers. UI used 100 retained frames per scenario
and policy after five warmups; native recording used 100 after three warmups.
Policy order rotated within each consumer process. Exact geometry, painter order,
model ticks and native readback were checked outside timing. GPU waits/readback
were untimed. Timings describe CPU submission/frame intervals, not presentation
or sustained GPU/storage throughput. Startup and burst costs were not measured.

Loaded cases used the same isolated 4-MiB loose file, verified warm 256-KiB reads,
one persistent external producer and urgent ready CPU arrivals as the preceding
consumer report. No CPU job waited on I/O. Each scenario joined its producer,
drained output residency to zero and removed its scratch source. Allocation
censuses ran separately after load stopped. No intrusive timing instrumentation
was added to the primary samples. Prior enabled/disabled instrumentation results
remain historical evidence; this change does not supply a fresh complete cost
comparison for every instrumentation/sanitizer configuration.

Raw XML/text, binary provenance and exploratory patches are retained outside
tracked source. All tables retain every final process; no follow-up runs replace
an adverse result. Times are microseconds, medians of run-level nearest-rank
P50/P95/P99. Ratios are paired per-process candidate/baseline percentiles, then
median (minimum-maximum), not pooled samples or confidence intervals. One hundred
samples provide limited P99 resolution. OS/core/driver variation is uncontrolled.

## Task waves and allocation census

The allocation request/byte totals are identical before/after the final change.
For one producer: roots use 768 requests/144,384 bytes, chains 1,276/175,880,
callbacks 2,176/325,632. Four producers multiply these totals by four. These are
requested allocations, not live/retained scheduler memory or process RSS.
The final flag adds no requested task-storage bytes on the validated toolchain.

W/P are workers/producers; R is arithmetic rounds. Each timing cell is P50/P95/P99.
Submission samples are retained independently in the raw XML; elapsed time also
includes joins, idle and handle cleanup. This probe does not isolate preparation,
queue delay and completion as separate uninstrumented percentile distributions.

| Topology W/P/R | Baseline elapsed us | Candidate elapsed us | P50 / P95 / P99 ratio (range) |
| --- | ---: | ---: | --- |
| roots 1/1/0 | 213.0/244.2/259.9 | 211.8/245.1/302.6 | 0.990 (0.948-1.015) / 1.004 (0.975-1.015) / 1.020 (1.004-1.297) |
| chain 1/1/0 | 254.6/293.9/335.6 | 245.3/298.9/335.1 | 0.963 (0.918-1.012) / 1.033 (0.983-1.043) / 0.999 (0.773-1.196) |
| callbacks 1/1/0 | 455.1/528.2/583.9 | 459.4/537.7/707.0 | 1.002 (0.993-1.024) / 1.018 (0.966-1.039) / 1.211 (0.886-1.271) |
| roots 1/1/128 | 202.1/251.2/274.4 | 196.8/242.5/287.3 | 0.967 (0.963-0.988) / 0.982 (0.965-1.009) / 1.018 (0.948-1.158) |
| chain 1/1/128 | 258.7/316.7/334.8 | 256.2/287.4/333.2 | 0.988 (0.897-1.041) / 0.927 (0.904-1.053) / 0.928 (0.862-1.414) |
| callbacks 1/1/128 | 460.2/556.4/737.2 | 448.0/579.4/689.2 | 0.973 (0.919-1.085) / 0.982 (0.964-1.130) / 1.071 (0.804-1.191) |
| roots 1/4/0 | 782.7/967.5/1139.8 | 747.7/869.8/934.3 | 0.953 (0.882-0.984) / 0.864 (0.656-0.958) / 0.774 (0.639-0.925) |
| chain 1/4/0 | 861.9/989.7/1243.9 | 857.3/973.3/1001.7 | 0.997 (0.974-1.024) / 0.983 (0.971-0.993) / 0.848 (0.721-0.869) |
| callbacks 1/4/0 | 1639.7/1875.5/2185.8 | 1538.3/1878.7/1963.8 | 0.934 (0.921-1.016) / 1.002 (0.881-1.044) / 0.817 (0.797-1.048) |
| roots 1/4/128 | 883.0/1084.4/1162.1 | 775.0/926.8/945.4 | 0.903 (0.817-0.937) / 0.855 (0.813-0.874) / 0.784 (0.638-0.814) |
| chain 1/4/128 | 914.5/1113.4/1188.2 | 879.2/1062.2/1171.4 | 0.969 (0.861-0.990) / 0.954 (0.902-1.032) / 0.950 (0.930-1.061) |
| callbacks 1/4/128 | 1753.8/1977.3/2112.2 | 1585.6/1933.8/2109.6 | 0.937 (0.885-0.976) / 0.981 (0.952-0.981) / 1.010 (0.954-1.015) |
| roots 4/1/0 | 285.5/345.7/392.6 | 290.9/342.3/360.5 | 1.008 (0.970-1.023) / 0.990 (0.913-1.068) / 0.963 (0.903-1.136) |
| chain 4/1/0 | 385.4/454.5/477.4 | 361.3/432.1/474.0 | 0.922 (0.896-1.013) / 0.939 (0.885-1.055) / 0.974 (0.905-1.128) |
| callbacks 4/1/0 | 609.1/687.2/770.0 | 589.4/644.7/717.4 | 0.968 (0.933-0.987) / 0.941 (0.908-0.977) / 0.956 (0.914-1.022) |
| roots 4/1/128 | 282.2/329.2/370.7 | 274.4/323.0/336.7 | 0.968 (0.957-1.027) / 0.949 (0.933-1.028) / 0.868 (0.824-0.968) |
| chain 4/1/128 | 383.7/440.4/512.0 | 373.1/427.3/455.6 | 0.980 (0.962-0.984) / 0.953 (0.943-1.006) / 0.922 (0.791-1.243) |
| callbacks 4/1/128 | 608.4/663.8/696.1 | 599.7/648.7/721.6 | 0.986 (0.972-0.987) / 0.988 (0.960-1.002) / 0.995 (0.990-1.068) |
| roots 4/4/0 | 871.6/1018.1/1093.3 | 859.0/987.5/1038.4 | 0.986 (0.958-1.000) / 0.968 (0.949-1.072) / 0.950 (0.768-1.475) |
| chain 4/4/0 | 1063.6/1246.2/1493.7 | 1067.8/1261.2/1306.3 | 1.004 (0.959-1.030) / 1.021 (0.944-1.021) / 0.907 (0.659-0.935) |
| callbacks 4/4/0 | 1908.1/2200.3/2430.8 | 1923.0/2163.5/2310.0 | 1.004 (0.987-1.039) / 0.971 (0.964-0.983) / 0.950 (0.939-0.990) |
| roots 4/4/128 | 876.7/1024.6/1137.3 | 882.6/1073.2/1431.1 | 1.008 (0.989-1.014) / 1.047 (0.969-1.119) / 1.258 (0.986-1.340) |
| chain 4/4/128 | 1043.4/1203.6/1260.5 | 1038.9/1261.7/1442.0 | 0.993 (0.991-1.013) / 1.038 (0.930-1.060) / 1.073 (0.861-1.206) |
| callbacks 4/4/128 | 1872.3/2087.3/2200.3 | 1873.7/2136.7/2306.7 | 1.004 (0.973-1.007) / 1.024 (0.963-1.053) / 1.030 (0.956-1.107) |

Four-worker/four-producer 128-round roots regress paired P99 to 1.258
(0.986-1.340), while zero-round roots have a 0.950 (0.768-1.475) ratio.
One-worker/one-producer zero-round callbacks regress P99 to 1.211
(0.886-1.271). Fewer explicit notifications do not establish a general latency
or throughput improvement. The cause of these tails has not been isolated.

## Same-policy consumer comparison

UI `chunks` corresponds to the raw probe's `candidate` label. Native names give
workers/draws/passes; both worker policies use equal command-list plans. Native
serial execution uses one list and is an end-to-end control, not an isolated
scheduler comparison. The following include both worker counts and all native
sizes, quiet and loaded, without selecting only improved policies.

| Case / policy | Baseline us P50/P95/P99 | Candidate us P50/P95/P99 | Paired P50 / P95 / P99 ratio (range) |
| --- | ---: | ---: | --- |
| ui-quiet-w1 resize_preview serial | 1259.8/1921.9/2123.7 | 1204.1/1825.9/1904.3 | 0.923 (0.917-1.034) / 0.995 (0.946-1.026) / 0.983 (0.811-0.987) |
| ui-quiet-w1 resize_preview single_task | 1543.6/2154.9/2429.4 | 1432.5/2067.4/2375.7 | 0.927 (0.918-0.928) / 0.964 (0.958-0.968) / 0.978 (0.914-1.143) |
| ui-quiet-w1 resize_preview chunks | 1585.5/2191.8/2278.6 | 1511.7/2191.9/2425.0 | 0.957 (0.855-0.994) / 1.034 (0.996-1.044) / 1.077 (0.793-1.102) |
| ui-quiet-w1 layout_reflow serial | 963.3/1417.2/1973.2 | 934.9/1157.7/1533.7 | 0.986 (0.954-0.991) / 0.816 (0.762-1.143) / 0.782 (0.723-1.214) |
| ui-quiet-w1 layout_reflow single_task | 1100.9/1656.0/2024.1 | 1016.6/1504.4/1699.8 | 0.923 (0.897-0.933) / 0.961 (0.873-1.009) / 0.840 (0.659-0.927) |
| ui-quiet-w1 layout_reflow chunks | 1148.1/1676.1/2135.2 | 1026.1/1446.6/1644.6 | 0.889 (0.875-0.908) / 0.981 (0.803-0.985) / 0.770 (0.604-0.995) |
| ui-loaded-w1 resize_preview serial | 1073.9/1704.6/1827.6 | 1227.1/1845.7/1928.2 | 1.143 (0.964-1.318) / 1.083 (0.990-1.092) / 1.099 (0.985-1.103) |
| ui-loaded-w1 resize_preview single_task | 1241.2/1845.1/1957.5 | 1453.8/1941.8/2032.9 | 1.131 (1.075-1.191) / 1.052 (0.986-1.185) / 1.039 (0.951-1.158) |
| ui-loaded-w1 resize_preview chunks | 1246.0/1879.2/2056.5 | 1299.2/1907.1/2129.9 | 1.018 (0.942-1.081) / 1.015 (0.895-1.115) / 1.036 (0.840-1.073) |
| ui-loaded-w1 layout_reflow serial | 975.7/1319.0/1679.5 | 966.9/1403.2/1619.9 | 0.991 (0.984-1.001) / 0.952 (0.882-1.127) / 0.938 (0.918-1.008) |
| ui-loaded-w1 layout_reflow single_task | 1062.0/1464.7/1917.6 | 1035.1/1604.2/1742.6 | 0.979 (0.973-0.993) / 0.968 (0.855-1.157) / 0.883 (0.803-0.925) |
| ui-loaded-w1 layout_reflow chunks | 1120.0/1579.2/2260.9 | 1078.1/1545.9/1812.7 | 0.963 (0.929-0.974) / 0.979 (0.843-1.015) / 0.773 (0.719-0.992) |
| ui-quiet-w4 resize_preview serial | 1272.1/1928.2/2054.2 | 1184.0/1768.2/1922.3 | 0.925 (0.908-1.040) / 0.857 (0.834-1.010) / 0.963 (0.888-0.999) |
| ui-quiet-w4 resize_preview single_task | 1652.8/2189.1/2494.7 | 1469.0/1973.8/2159.1 | 0.904 (0.889-0.934) / 0.896 (0.884-0.909) / 0.865 (0.865-1.032) |
| ui-quiet-w4 resize_preview chunks | 1666.9/2271.9/2800.6 | 1367.0/1936.3/2115.7 | 0.820 (0.764-0.874) / 0.838 (0.829-0.863) / 0.801 (0.676-0.855) |
| ui-quiet-w4 layout_reflow serial | 1017.3/1579.2/1930.1 | 957.2/1482.0/1708.1 | 0.945 (0.916-0.962) / 0.946 (0.666-0.966) / 0.824 (0.814-1.177) |
| ui-quiet-w4 layout_reflow single_task | 1358.0/1721.4/2211.2 | 1193.2/1678.2/1876.0 | 0.879 (0.826-1.002) / 0.975 (0.779-1.001) / 0.858 (0.743-1.037) |
| ui-quiet-w4 layout_reflow chunks | 1339.5/1927.7/2257.4 | 1072.9/1618.0/1671.5 | 0.799 (0.777-0.815) / 0.785 (0.727-0.904) / 0.769 (0.709-0.884) |
| ui-loaded-w4 resize_preview serial | 1132.6/1764.9/2073.1 | 1128.0/1796.0/1940.8 | 1.007 (0.915-1.017) / 1.024 (0.980-1.032) / 0.936 (0.879-1.009) |
| ui-loaded-w4 resize_preview single_task | 1365.5/1935.9/2103.5 | 1298.7/1868.5/2078.0 | 0.935 (0.896-0.985) / 0.985 (0.965-1.042) / 1.010 (0.975-1.018) |
| ui-loaded-w4 resize_preview chunks | 1334.8/1962.0/2194.1 | 1300.9/1966.7/2185.4 | 0.975 (0.906-1.034) / 1.002 (0.896-1.144) / 0.996 (0.923-1.047) |
| ui-loaded-w4 layout_reflow serial | 981.3/1569.5/1801.9 | 977.1/1179.7/1568.6 | 0.996 (0.973-1.009) / 0.752 (0.699-1.268) / 0.866 (0.846-0.975) |
| ui-loaded-w4 layout_reflow single_task | 1155.2/1569.5/1745.6 | 1071.1/1465.4/1848.3 | 0.924 (0.904-1.000) / 0.940 (0.934-1.078) / 0.963 (0.899-1.181) |
| ui-loaded-w4 layout_reflow chunks | 1133.8/1446.6/1811.9 | 1095.4/1362.3/1667.2 | 0.957 (0.918-0.988) / 0.914 (0.869-1.131) / 0.920 (0.699-1.108) |
| renderer-quiet w1/d64/p1 serial | 45.7/61.7/67.7 | 45.1/59.2/65.8 | 0.985 (0.978-1.042) / 0.992 (0.799-1.081) / 0.972 (0.948-1.105) |
| renderer-quiet w1/d64/p1 single_task | 74.8/101.8/121.2 | 71.4/107.6/115.1 | 0.955 (0.905-1.044) / 1.063 (0.872-1.081) / 0.974 (0.875-1.243) |
| renderer-quiet w1/d64/p1 chunks | 76.8/113.0/131.3 | 74.7/98.0/116.2 | 0.973 (0.897-1.045) / 0.867 (0.762-1.095) / 0.885 (0.768-1.145) |
| renderer-quiet w1/d4096/p1 serial | 494.9/545.5/612.4 | 493.2/539.4/563.4 | 0.997 (0.966-1.003) / 0.989 (0.951-1.011) / 0.926 (0.770-0.939) |
| renderer-quiet w1/d4096/p1 single_task | 545.4/619.2/766.5 | 531.7/626.5/726.4 | 1.000 (0.954-1.026) / 1.018 (0.917-1.064) / 0.948 (0.695-1.189) |
| renderer-quiet w1/d4096/p1 chunks | 553.1/618.3/715.5 | 534.6/603.2/663.9 | 0.979 (0.937-0.991) / 0.988 (0.960-0.991) / 0.943 (0.686-0.965) |
| renderer-quiet w1/d16384/p8 serial | 2138.5/2293.5/2658.1 | 2113.0/2236.2/2333.7 | 0.991 (0.988-1.002) / 0.972 (0.970-0.999) / 1.020 (0.696-1.267) |
| renderer-quiet w1/d16384/p8 single_task | 2215.5/2370.1/2543.4 | 2193.1/2396.5/2616.1 | 0.990 (0.980-1.021) / 1.011 (0.986-1.025) / 1.034 (0.756-1.129) |
| renderer-quiet w1/d16384/p8 chunks | 2208.8/2370.4/2462.9 | 2176.9/2354.9/2445.1 | 0.985 (0.983-0.986) / 0.993 (0.979-1.011) / 1.016 (0.985-1.031) |
| renderer-quiet w4/d64/p1 serial | 46.2/57.5/65.6 | 45.0/62.3/69.2 | 0.974 (0.957-1.084) / 1.087 (0.950-1.113) / 1.055 (0.952-1.107) |
| renderer-quiet w4/d64/p1 single_task | 82.8/108.6/131.2 | 77.9/107.7/130.4 | 0.941 (0.893-1.088) / 0.992 (0.903-1.039) / 0.932 (0.869-1.062) |
| renderer-quiet w4/d64/p1 chunks | 90.0/118.2/138.2 | 87.8/117.0/157.6 | 1.001 (0.930-1.031) / 0.990 (0.823-1.060) / 1.176 (0.722-1.186) |
| renderer-quiet w4/d4096/p1 serial | 488.7/539.2/575.6 | 490.1/546.6/613.9 | 1.003 (0.997-1.007) / 0.994 (0.923-1.035) / 0.999 (0.769-1.419) |
| renderer-quiet w4/d4096/p1 single_task | 544.7/612.7/647.7 | 542.6/591.4/717.5 | 0.984 (0.977-1.002) / 0.952 (0.925-1.021) / 1.153 (0.892-1.232) |
| renderer-quiet w4/d4096/p1 chunks | 528.6/599.6/656.2 | 529.5/613.7/693.6 | 0.994 (0.978-1.025) / 0.982 (0.961-1.033) / 1.057 (0.995-1.151) |
| renderer-quiet w4/d16384/p8 serial | 2055.8/2226.9/2497.1 | 2024.4/2191.9/2275.9 | 0.985 (0.947-1.030) / 0.998 (0.951-1.005) / 0.896 (0.813-1.042) |
| renderer-quiet w4/d16384/p8 single_task | 2117.0/2265.6/2584.2 | 2109.4/2288.6/2951.1 | 0.994 (0.953-1.013) / 1.010 (0.979-1.053) / 1.070 (0.896-1.274) |
| renderer-quiet w4/d16384/p8 chunks | 2062.8/2421.4/3154.9 | 2051.8/2249.5/2669.5 | 0.995 (0.911-1.023) / 0.933 (0.877-0.984) / 0.846 (0.737-1.226) |
| renderer-loaded w1/d64/p1 serial | 53.6/69.5/72.9 | 54.3/68.2/75.8 | 0.991 (0.978-1.082) / 0.991 (0.936-1.037) / 1.043 (0.905-1.331) |
| renderer-loaded w1/d64/p1 single_task | 100.7/148.7/180.6 | 97.0/139.0/159.5 | 0.963 (0.893-0.995) / 0.798 (0.776-1.239) / 0.836 (0.665-1.254) |
| renderer-loaded w1/d64/p1 chunks | 116.3/202.1/233.4 | 112.1/167.4/205.3 | 0.967 (0.816-0.982) / 0.828 (0.694-1.058) / 0.880 (0.706-1.165) |
| renderer-loaded w1/d4096/p1 serial | 517.5/555.6/583.0 | 519.5/569.2/605.8 | 1.003 (1.001-1.004) / 1.024 (1.021-1.026) / 1.016 (0.976-1.056) |
| renderer-loaded w1/d4096/p1 single_task | 573.9/639.1/670.5 | 570.1/638.3/718.6 | 0.994 (0.972-1.005) / 1.002 (0.978-1.030) / 1.104 (0.841-1.149) |
| renderer-loaded w1/d4096/p1 chunks | 617.4/683.4/726.9 | 619.1/691.8/782.4 | 1.003 (0.974-1.017) / 1.012 (0.984-1.023) / 1.071 (0.949-1.108) |
| renderer-loaded w1/d16384/p8 serial | 2118.8/2212.5/2298.0 | 2123.4/2227.5/2302.8 | 1.002 (1.000-1.007) / 1.005 (0.995-1.023) / 1.011 (0.989-1.037) |
| renderer-loaded w1/d16384/p8 single_task | 2176.9/2298.7/2347.2 | 2189.2/2310.5/2533.2 | 1.006 (1.000-1.011) / 1.018 (0.999-1.053) / 1.033 (0.997-1.079) |
| renderer-loaded w1/d16384/p8 chunks | 2250.7/2371.0/2423.9 | 2261.2/2506.5/3131.7 | 1.005 (0.999-1.015) / 1.046 (1.031-1.070) / 1.292 (1.063-1.331) |
| renderer-loaded w4/d64/p1 serial | 50.9/71.5/73.7 | 50.7/67.0/73.6 | 0.996 (0.978-1.011) / 0.955 (0.928-1.002) / 1.027 (0.935-1.068) |
| renderer-loaded w4/d64/p1 single_task | 95.5/129.3/138.5 | 92.6/113.8/129.9 | 0.970 (0.949-0.974) / 0.968 (0.880-1.045) / 0.941 (0.938-0.948) |
| renderer-loaded w4/d64/p1 chunks | 100.1/127.0/168.3 | 92.8/110.6/140.4 | 0.985 (0.923-0.995) / 0.894 (0.796-1.052) / 0.744 (0.701-0.940) |
| renderer-loaded w4/d4096/p1 serial | 518.9/559.5/572.0 | 520.4/556.1/593.3 | 1.010 (0.993-1.010) / 0.992 (0.990-1.015) / 0.993 (0.991-1.212) |
| renderer-loaded w4/d4096/p1 single_task | 576.7/629.8/648.7 | 573.8/607.8/624.3 | 0.996 (0.995-0.998) / 0.980 (0.965-1.021) / 0.962 (0.949-1.107) |
| renderer-loaded w4/d4096/p1 chunks | 532.4/570.8/694.4 | 531.7/574.6/680.9 | 1.004 (0.996-1.032) / 1.008 (0.994-1.026) / 1.019 (0.711-1.031) |
| renderer-loaded w4/d16384/p8 serial | 2104.1/2233.9/2354.8 | 2084.0/2208.6/2281.2 | 0.990 (0.968-1.018) / 0.989 (0.968-1.013) / 0.954 (0.947-0.980) |
| renderer-loaded w4/d16384/p8 single_task | 2172.3/2340.5/2724.2 | 2126.0/2281.5/2374.6 | 0.979 (0.959-1.022) / 0.975 (0.969-1.044) / 0.872 (0.833-1.077) |
| renderer-loaded w4/d16384/p8 chunks | 2039.3/2207.5/2310.2 | 2036.2/2182.4/2220.0 | 1.005 (0.975-1.007) / 0.989 (0.980-0.994) / 0.956 (0.867-0.968) |

Quiet four-worker chunks resize/reflow show paired P50/P95 ratios of
0.820/0.838 and 0.799/0.785. Loaded resize ratios are 0.975/1.002; loaded reflow
0.957/0.914. Thus the quiet-frame observations do not establish the same benefit
under competition. Serial controls also move: quiet resize P95 is 0.857 and
loaded reflow P95 is 0.752, with wide ranges. These movements do not establish
the cause of the changes or justify attributing the full frame gain to the
seven-broadcast reduction. Large native quiet chunks P50/P95 are 0.995/0.933;
loaded 1.005/0.989. The native throughput/latency goal is not demonstrated.

## Unchanged policy goals

These are within-candidate policy ratios, retaining paired process ranges.
UI compares single-task/chunks; native compares chunks/single-task. They are
separate from the same-policy implementation comparison above.

| Four-worker case | P50 / P95 / P99 policy ratio (range) | Relative goal |
| --- | --- | --- |
| ui-quiet resize_preview | 1.060 (1.054-1.162) / 1.047 (1.003-1.073) / 1.029 (0.946-1.258) | Unmet |
| ui-quiet layout_reflow | 1.115 (1.078-1.144) / 0.999 (0.963-1.167) / 1.150 (1.036-1.167) | Unmet |
| ui-loaded resize_preview | 1.007 (0.941-1.013) / 0.987 (0.893-1.033) / 0.980 (0.932-0.987) | Unmet |
| ui-loaded layout_reflow | 0.996 (0.978-1.003) / 1.076 (1.074-1.087) / 1.102 (0.942-1.342) | Unmet |
| renderer-quiet w4/d16384/p8 | 0.975 (0.937-0.988) / 0.947 (0.946-0.987) / 0.950 (0.905-1.013) | Unmet |
| renderer-loaded w4/d16384/p8 | 0.952 (0.936-0.958) / 0.950 (0.914-0.970) / 0.930 (0.866-0.994) | Unmet |

Neither consumer satisfies its simultaneous policy goals. The largest candidate
menu P95 is 14.8 us and dense resize/reflow P95 is 2295.1 us across
both worker counts and load states. Dense worker requested PMR peak remains
4,779,077 bytes and retained PMR 2,653,085; coordinator peak is 4,778,949.
All policy destructions verify zero live PMR. Separate dense allocation censuses
remain 24 requests/3,832 bytes for single-task and 160/23,160 for chunks;
coordinator execution remains 10/1,512. These scoped observations do not measure
native/GPU memory, complete scheduler retention or process RSS.

## Reproduction and local evaluator

Use the same build components/dependency preparation as the
[consumer report](job_consumer_acceptance.md#collection-and-reproduction), then run
`atlas_jobs_benchmark --task-storage-study`, UI readiness with/without `--load`
and `--workers=1`, and native `--policy` / `--policy-load`. Keep immutable baseline
and candidate executables, retain hashes/raw output, and alternate three process
pairs with competing builds/tests stopped. Separate enabled instrumentation runs
from these primary timings.

```powershell
python -m scripts.dev.job_consumer_budget ui_quiet_0.txt ui_quiet_1.txt ui_quiet_2.txt
python -m scripts.dev.job_consumer_budget --native renderer_loaded_0.txt renderer_loaded_1.txt renderer_loaded_2.txt
```

Run the evaluator separately for each load state. Both schemas require
`stream_load=0` for quiet runs or `stream_load=1` for loaded runs. Repeated
field names on one line invalidate the report, even when the values agree.
Native adapter names remain part of the full header used for comparison.
The evaluator rejects wrong schemas, smoke/truncated/duplicate/nonfinite samples,
mixed headers, wrong workload dimensions, missing PMR censuses and unequal
worker command-list counts. UI
primary metadata must disable instrumentation. Native headers do not expose all
instrumentation policies: retain external build/binary provenance. Ratios are
recomputed from every raw sample; an individual absolute limit violation is
not erased by a median. The JSON scope is `consumer_policy_timing_only`.
Exit success means a valid report was emitted; inspect `goals_met` for the local
policy goals. It does not certify output correctness or close #35. Ordinary CI
tests deterministic arithmetic/schema and never enforces host wall-time goals.

## Rejected exploratory variants

Before the final comparison, a leaf-body experiment removed one completion-lock
acquisition when no child had ever been admitted, keeping cleanup outside locks.
Its controlled test failed with one acquisition before the change and passed
with zero after it; 378 jobs checks and 774 consumer checks passed, with one
filesystem capability skipped. Three alternating process pairs still failed
the consumer goals. Quiet four-worker reflow single-task P95/P99 ratios were
1.163/1.334, despite the lock reduction. Serial-control movement does not excuse
those results. That native change and its implementation-specific test were
discarded, not combined with the final notification candidate.

A subsequent waiter-count prototype removed the same seven broadcasts but
increased requested storage by eight bytes per task (roots 144,384 to 145,408
bytes per one-producer wave). Three complete pairs also failed the shared gate;
it was replaced with the sticky lifecycle flag before final collection. Raw
results/patches for both exploratory variants remain separate from the final
matrix. Their source is not part of the delivered runtime and their observations
do not certify acceptance or replace adverse final samples.

## Validation and remaining blockers

The two controlled parent/idle-wait tests failed before implementation, observing
seven broadcasts, and passed with zero intermediate broadcasts after it. Existing
multiple-waiter, callback-affinity, observer, bounded admission, cancellation,
failure cleanup and shutdown tests remain active. No worker notification or
public task timing contract changed.

Out-of-tree `cmake --build` and `ctest --no-tests=error --output-on-failure -j 3`
passed all 379 jobs/benchmark/diagnostics checks in Release and MSVC `/analyze`.
Debug ASan discovered 380: 300 passed and 80 allocation-interceptor checks were
intentionally skipped with checked STL. Consumer Release, Debug ASan and MSVC
`/analyze` each discovered 775: 774 passed, one unsupported filesystem-link
capability skipped. Skipped checks are not passing checks. The final clang-tidy
run passed both changed implementation units, the test unit and included owned
headers. Repeated completion-wait, callback, lifecycle and priority coverage
passed 86 tests per iteration for 100 iterations (8,600 executions).

Tooling pytest passed 595 checks with seven native-probe skips in the broad run;
the corrected benchmark environment then passed all 23 focused range/storage/
budget checks, including those seven previously skipped checks. The new evaluator
has 16 deterministic checks; its initially missing module failed collection
before implementation. Primary consumer processes and all four evaluator groups
completed successfully, with `goals_met=false` in every group.
Final component-contract, impact and format-selection pytest checks passed all
137 cases. Pinned jobs/Python formatting, repository checks and diff review passed.

At this revision, the open acceptance work included a repeated useful-work,
range/grain/worker/producer crossover sweep proving a lower profitable job size;
separate preparation/queue/join attribution; resolving adverse task-wave tails;
meeting the unchanged quiet/loaded consumer targets; and completing agreed
live/retained memory and per-policy urgent/cancellation latency budgets. The
current urgent distributions combine policies and do not prove deadlines.
The shared coordinator broadcast domain still permits unrelated waiters to wake
when another task with a registered wait completes. Any further wait-domain
change must preserve mailbox affinity, multiple waiters, idle/observer retirement
and shutdown liveness. No automatic policy/default change is justified here.
Native Windows LLVM ThreadSanitizer remains unavailable; these checks do not
prove absence of races. This evidence alone did not satisfy #35 or its dependent
performance targets; the later acceptance decision is recorded in the final report.
