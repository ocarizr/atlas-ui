# Atlas memory

`atlas::memory` provides a concurrent `checked_resource` for explicit, recoverable
allocation. An adapter for `std::pmr::memory_resource` serves exception-enabled
consumers such as jobs and streaming. Both use the same checked backend.

The application chooses the resource and owns its lifetime. A library may borrow
or retain it according to its public contract; it must not replace the global heap
or install a process-wide PMR default as a hidden side effect.

## Backend and scope

The pinned vcpkg manifest currently supplies mimalloc 3.5.3 under the MIT license.
The overlay keeps the upstream allocator source/version/checksum and disables
Windows CRT redirection, including the separate `MI_WIN_REDIRECT` switch. Explicit
`mi_malloc_aligned`/`mi_free_size_aligned` calls coexist with other heaps. No per-thread private
heap is exposed or managed by consumers.

`ATLAS_MEMORY_BACKEND` selects `auto`, `mimalloc` or `system`:

- `auto` uses mimalloc in normal builds and the system backend with native ASan.
- `system` pairs aligned nonthrowing allocation and aligned delete for both paths.
- Explicit mimalloc with native ASan is rejected until that vendor/toolchain
  combination has a separately validated instrumentation contract.

The backend is visible through `backend_name()`. ASan validation of the system
configuration does not imply that mimalloc-managed memory is instrumented.

Only allocations explicitly routed through this resource use this policy. Ordinary
`new`, `malloc`, STL containers with their default allocators, job metadata,
third-party DLL heaps and factory/shared-pointer metadata keep their existing
allocation paths. This increment does not replace allocation throughout the process.
Future systems can use the same PMR resource without adding a mimalloc dependency.
Current application bootstrap code injects it into job scratch; the streamer accepts
the same resource when composed with an asset catalog.

## Checked allocations

Include `<atlas/memory/checked_resource.hpp>` to use
`checked_resource::try_allocate`. It returns a move-only `allocation` or an
`allocation_errc`. This interface, its compiled implementation, the memory unit
tests and the memory benchmark build with exception handling disabled.

```cpp
atlas::memory::checked_resource resource;
auto attempt = resource.try_allocate(4096, 64);
if (const auto* error = attempt.error_if())
{
    return outcome::failure(*error);
}
auto bytes = attempt.value_if()->bytes();
// Use bytes while the allocation and its resource are alive.
```

A size above `PTRDIFF_MAX` yields `invalid_size`. Alignment must be a power of
two no larger than `PTRDIFF_MAX`, otherwise the request yields `invalid_alignment`.
A backend refusal yields `exhausted`. Zero bytes still acquire storage and count
as one allocation. The owner returns storage automatically, including on early
return or after moving it to another thread. Keep the original resource alive
through release. Never manually deallocate the borrowed span.

## PMR compatibility and lifetime

`<atlas/memory/memory_resource.hpp>` requires exception support in the caller.
The inline adapter retains `make_resource`, the PMR interface and `try_allocate`.
It shares counters between checked and PMR requests. For a refused PMR request
the checked call returns first. The adapter then delegates to the standard
`std::pmr::null_memory_resource()`, which reports `std::bad_alloc` in the caller.
No exception crosses the checked backend. PMR callers must provide a valid
alignment. Validate untrusted alignment with `try_allocate` to receive a typed
error.

Rebuild C++ consumers with the matching headers and library. The adapter layout
and allocation implementation changed. Clients without unwinding must switch
to `checked_resource` or `make_runtime_resource` from `runtime_resource.hpp`.
The runtime adapter accounts for ordinary PMR container storage through
`new_delete_resource`. Checked requests, including streamer payloads, use the
selected backend. The combined totals no longer measure mimalloc alone.
Standard container and shared-owner metadata allocation still depends on the
runtime's allocation contract. Use explicit limits and checked allocation
when refusal must be recoverable.

```cpp
auto allocations = atlas::memory::make_resource();
atlas::jobs::job_system_options options;
options.scratch.upstream = allocations.get();
atlas::jobs::job_system jobs{options};

atlas::streaming::asset_streamer streamer{jobs, catalog, {}, allocations};
// Request bytes and schedule ready consumers here.
streamer.shutdown();
jobs.shutdown();
```

Keep `allocations` alive until all borrowing scratch scopes and PMR containers
finish. Job scratch retains its existing block/budget/bulk-release policy; this
resource supplies its upstream blocks. It does not change child-job lifetimes.

The streamer retains shared allocator ownership in its buffers. Outputs may outlive
both the streamer and the original owner; releasing the last output releases that
ownership. General PMR containers borrow a raw resource pointer and do not obtain
that shared-lifetime guarantee automatically.

Allocation/deallocation may run concurrently and on different threads. Return each
pointer through its original resource with the original size/alignment. Resources
compare equal only by identity. Never mix a PMR allocation with CRT `free`, raw
`delete` or another resource's accounting. Empty allocations remain paired, and
requests exceeding `PTRDIFF_MAX` fail with `std::bad_alloc` before backend admission.

## Recoverable reservations

For an operation with a known scratch or output budget, bind a
`reservation_buffer` from `<atlas/memory/reservation.hpp>` to a dedicated span of
preallocated bytes. Reserve all required buffers before publishing state or
invoking a consumer. Each buffer supports one live reservation. Use separate,
nonoverlapping buffers for resources that must be held together.

```cpp
alignas(64) std::byte storage[4096]{};
atlas::memory::reservation_buffer scratch{storage};
auto attempt = scratch.try_reserve(requested_bytes, 64);
if (const auto* error = attempt.error_if())
{
    return outcome::failure(*error);
}
auto bytes = attempt.value_if()->bytes();
// Use the aligned bytes while attempt owns the reservation.
```

The result owns the reservation or a `reservation_error` containing the reason,
size and alignment. Zero size or size above `PTRDIFF_MAX` yields `invalid_size`.
Alignment must be a power of two no larger than `PTRDIFF_MAX`. Insufficient
space including padding yields `exhausted`. A fitting request while another
lease is live yields `busy`. Refusals leave storage and ownership unchanged.
There is no heap fallback. `reserved_bytes()` samples live payload bytes.

Keep the buffer and its backing storage alive and exclusively dedicated to
these reservations. Moving transfers ownership. Destruction, including early
return after a later refusal, releases it once and permits reuse on another
thread. Destroy any constructed objects first. Release neither clears the
bytes nor undoes writes, so publish only after successful admission.

### Global exhaustion

PMR allocation keeps its standard throwing contract. It never signals failure
with a null pointer. Heap exhaustion while creating storage, shared owners,
growing containers or using third-party libraries remains outside the
recoverable reservation guarantee. Treat global exhaustion as fatal unless an
existing boundary explicitly guarantees recovery and cleanup. A composition
root may record a numeric failure through the
[emergency log](../diagnostics/README.md#emergency-memory-reports) prepared
beforehand. Avoid formatting, ordinary logging and trace export during exhaustion.

## Observation and performance

`make_resource({true})` enables successful allocation/release counts, live requested
bytes and their high-water mark. Counters default to disabled to avoid shared
atomic updates on every allocation. Snapshots are observational, not globally atomic.
Failed requests do not change the counters.

These counters exclude allocator metadata/caches, virtual reservations, committed
pages, alignment overhead and unrelated allocations. They measure ownership of
requested bytes, not total memory pressure or fragmentation. Streamer admission
budgets and job scratch budgets remain separate responsibilities.

The Release `atlas_memory_benchmark` compares aligned nonthrowing system allocation
with `try_allocate` on the configured resource, with counters disabled.
It measures batches of sixteen allocations/frees,
touching only endpoints, at 64 B, 4 KiB, 64 KiB and 4 MiB. After warmup it reports
the median of five samples of 64 batches. `--smoke` shortens the run for CTest and
checks usable storage and checksums. A refusal releases the partial batch and
exits with status 1. There is no timing threshold. This is allocation churn,
not disk throughput, full-buffer initialization or a fragmentation/working-set study.

`--accounted` runs the full configured backend with counters enabled. It
checks cumulative calls and releases (including warmup), zero live bytes
after each size and a peak of sixteen blocks. See the [memory audit](../../docs/memory_audit.md)
for measurements with and without counters and retained streamer outputs.

```powershell
cmake --build --preset windows-release --target atlas_memory_benchmark
./build/windows-msvc/benchmarks/memory/Release/atlas_memory_benchmark.exe
```

The following historical Windows x64 / MSVC Release medians measured the earlier
PMR entry points in nanoseconds per allocation/free pair with counters disabled.
The checked benchmark includes ownership transfer and requires a fresh baseline.

| Requested bytes | System baseline | Mimalloc resource |
| --- | ---: | ---: |
| 64 B | 24.0 | 6.0 |
| 4 KiB | 21.4 | 26.5 |
| 64 KiB | 2422.6 | 49.9 |
| 4 MiB | 9510.2 | 267.2 |

This warmed batch workload favors allocator reuse, touches only endpoints and is
not a controlled project-wide speedup study. Mimalloc was slower at 4 KiB in this
run. Cached pages can reduce allocation latency while retaining memory; these
numbers do not establish lower committed memory, less fragmentation or faster asset
loading. Reproduce on representative workloads before tuning policy.

## Validation boundaries

The `memory` CI component imports `atlas::result` and needs only the memory/testing vendor products.
`memory-integration` separately tests job scratch, loose-file buffers, cancellation,
callback failures and allocator lifetime with imported consumer prerequisites.
The benchmark allocation counter delegates standard allocation to a separate
shared runtime so that global replacements preserve the system allocation contract. The installed-kit test in
`tests/tooling/test_memory_consumer.py` checks both client modes, including
PMR failure, cleanup, and rejection of PMR use without unwinding.
Native Windows tests assert that no process-wide redirector is loaded. Shared
contract tests cover aligned/empty allocations, size rejection, identity, optional
accounting, concurrent callers and cross-thread release. Run normal mimalloc and
system/ASan configurations; Windows ThreadSanitizer remains unavailable.

Allocator selection does not guarantee zero fragmentation or solve false sharing
between logically independent data. Representative retained-buffer, workload latency
and process commit/working-set measurements remain necessary before claiming a
project-wide performance or memory improvement.

References: [mimalloc integration and licensing](https://github.com/microsoft/mimalloc),
[PMR resource contract](https://eel.is/c++draft/mem.res), and
[job scratch ownership](../jobs/README.md#scoped-scratch-memory).
