/** @file @brief Requested-byte census isolated from all primary timing executables. */
#pragma once
#include <cstddef>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief Requested C++ allocation bytes, excluding headers, allocator overhead and native memory.
struct memory_snapshot
{
    std::size_t calls;     ///< Allocations belonging to this census generation.
    std::size_t requested; ///< Cumulative requested bytes, not live memory.
    std::size_t live;      ///< Requested bytes whose matching delete has not run.
    std::size_t peak;      ///< Highest simultaneous requested-byte ownership.
    std::size_t frees{};   ///< Matching deletes, including late and zero-size releases.
};

/// @brief Start a distinct census, returning zero on exhaustion. Late frees retain their
/// generation.
std::size_t begin_memory_census() noexcept;
/// @brief Stop charging new allocations without forgetting outstanding generations.
void pause_memory_census() noexcept;
/// @brief Read after worker joins. Unknown generations have no observed requests.
memory_snapshot read_memory_census(std::size_t generation) noexcept;
/// @brief Report the fixed observer header cost separately from requested allocation bytes.
std::size_t memory_observer_header_bytes() noexcept;
} // namespace atlas::jobs_diagnostics::benchmarks
