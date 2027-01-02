# Data and behavior memory audit

Stage 6 of 7 in the [ownership inventory](memory_audit.md) for
[#116](https://github.com/ocarizr/atlas-ui/issues/116) covers seven libraries.
The issue remains open for assets and host processes.

## Reproduction and scope

Configure Windows x64 with tests and benchmarks enabled, automatic profiling
and components `ui-content;ui-scripting;ui-text` plus their build dependencies.
In a single-configuration MSVC Release build, run the following from the build
directory. Repeat five times with fresh processes.

```powershell
cmake --build . --target atlas_model_memory_benchmark atlas_script_memory_benchmark atlas_catalog_memory_benchmark
ctest -V --no-tests=error -R 'atlas_(model|script|catalog)_memory_benchmark[.]smoke'
```

Reference runs used VS 2022 MSVC 14.44, SDK 10.0.26100.0 and profiling off.
Each process runs the small case first. Phase rows give name, size, C++ calls,
cumulative requested bytes, simultaneous peak, live bytes at phase end and
instrumented microseconds. Additional named rows report resource or index
counters. Byte counts were stable across five processes. Times below are
medians for orientation only.

Each [window](../benchmarks/data_behavior/sample.hpp) follows its own new/delete
cohort through late frees. Inputs, previously allocated buffers and objects
moved into a phase keep their original attribution. All measured cohorts
balanced after owner teardown. The injected PMR resources, Lua statistics and
publication counters provide separate views that can overlap. Never add their
peaks. Private DLL heaps, allocator overhead, native stacks, process commit
and long-running garbage collection are outside this census.

## Model ingestion and two-way bindings

The [model probe](../benchmarks/data_behavior/model.cpp) builds 16 and 128
named numeric fields. Each name exceeds inline string capacity. Both inputs
are serialized before measurement. XML keeps the parsed definition alongside
the compiled schema. AVMP releases its internal temporary definition before
returning. Both must expose every field and truncated AVMP must fail.

| Phase | Peak at 16 | Peak at 128 | Live at 128 | Calls at 128 | µs at 128 |
| --- | ---: | ---: | ---: | ---: | ---: |
| XML and compile | 5,152 | 37,797 | 37,797 | 1,063 | 165.4 |
| AVMP decode | 4,936 | 36,861 | 23,510 | 389 | 56.2 |
| Model construction | 688 | 688 | 688 | 2 | 5.3 |
| Session and bindings | 328 | 328 | 296 | 131 | 40.2 |
| Dirty write-back through publication | 0 | 0 | 0 | 0 | 24.8 |
| Clean publication | 0 | 0 | 0 | 0 | 0.6 |

Prepared decoding reduces cumulative requests from 97,617 to 36,861 bytes
at 128 fields, but only saves 936 peak bytes. Both paths need construction
space. The model PMR peak with default limits grows from 64,128 to 68,608
bytes. Binding PMR peaks of 2,688 and 21,504 bytes correspond to 168 bytes
per slot with capacity matched to field count. Budget the configured slots
even when few fields change. The fixture prebuilds targets and reserves handle
storage. It rejects one extra binding, warms command storage, checks all
updated opacities and verifies zero callbacks on a subsequent model change
after adapter destruction. UI command application is outside the phase timers.

## Shared Lua domain and UI event handlers

The [script probe](../benchmarks/data_behavior/script.cpp) registers one source
and one model context. It creates one interpreter at both sizes, allocates a
vector of individually owned handlers, then routes one pointer event per
handler per frame. The second frame includes model flush and value verification.

| Phase | Peak at 1 | Peak at 32 | Live at 32 | Calls at 32 | µs at 32 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Domain and instances | 13,727 | 92,062 | 91,998 | 283 | 698.4 |
| UI handler ownership | 112 | 3,584 | 3,584 | 33 | 4.1 |
| Warm events | 160 | 160 | 0 | 96 | 37.1 |
| Syntax failure | 2,120 | 2,120 | 0 | 5 | 35.7 |
| Replace first instance | 2,376 | 2,376 | 2,312 | 8 | 32.8 |

Warm events request 160 bytes each, 5,120 cumulative at 32. Serial release
keeps the peak flat. Source registration for each replacement precedes its
window. Syntax failure preserves the old handle. Successful replacement
invalidates the old handler. After removing every instance, the interpreter
still owns 30,875 and 207,638 Lua bytes respectively, compared with 18,132
and 226,255 just after creation. Removal alone cannot guarantee a drop in
usage. Lua and resource peaks agree at 31,059 and 234,214 bytes. The resource
returns to zero after shutdown and destruction.

## Catalog validation and publication

The [catalog probe](../benchmarks/data_behavior/catalog.cpp) uses English
fallback and Portuguese translations with 16 or 128 keys per language.
Caller scratch takes 64 or 512 bytes. A short span reports the required
capacity. Exact capacity and a late unknown translation key share the same
scratch. Together these three validations issue zero C++ requests.

| Phase | Peak at 16 | Peak at 128 | Live at 128 | Calls at 128 | µs at 128 |
| --- | ---: | ---: | ---: | ---: | ---: |
| XML parse | 17,014 | 124,629 | 96,382 | 805 | 183.1 |
| Move parsed table into context | 1,448 | 8,655 | 8,655 | 10 | 33.9 |
| Pre-cancelled copy | 11,214 | 88,270 | 0 | 259 | 51.2 |
| Pre-cancelled move | 0 | 0 | 0 | 0 | 10.7 |
| Reject changed schema | 1,024 | 6,887 | 0 | 7 | 42.0 |
| Publish moved replacement | 1,216 | 8,423 | 8,399 | 9 | 50.1 |

The reload API takes a value. Copying an lvalue constructs both language
tables before cancellation can be observed. Moving a disposable candidate
avoids that extra copy. Preparing the candidate still costs memory. Neither
rejection advances the revision or notifies observers. A valid replacement
notifies once, preserves the key and leaves the earlier owned resolution
readable after context destruction. Publication statistics report five
requests for 800 or 6,176 bytes, covering only part of the full reload.

## Regression policy

The smoke tests enforce positive peak ceilings for measured allocating paths
on Windows x64 Release with unchecked iterators. Fixed and per-item allowances
in each probe cover both reference sizes with headroom for toolchain variation.
Additional call ceilings catch repeated transient binding and event allocations
even if their peaks stay flat. The model and binding resource peaks and the
Lua high-water mark have separate ceilings. Lifetime checks, allocation-free
validation and warm model phases run in every configuration. Moving a cancelled
candidate requires zero requests with unchecked iterators. Checked STL builds
allow up to 64 bytes for iterator proxies (32 observed with Debug ASan).
All proxies must retire, including those owned by moved-from vectors.
These limits apply only to the fixed workloads above. Changes require a fresh
comparison at both sizes and an explanation of the affected ownership.
