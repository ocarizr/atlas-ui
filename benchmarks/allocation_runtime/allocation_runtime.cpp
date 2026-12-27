/** @file @brief Default allocation functions isolated from executable-local replacements. */
#include "allocation_runtime.hpp"

#include <new>

namespace atlas::benchmarks::allocation_runtime
{
/// @brief Delegate allocation to the CRT across the benchmark replacement boundary.
void* allocate(std::size_t bytes, std::size_t alignment)
{
    return alignment ? ::operator new(bytes, std::align_val_t{alignment}) : ::operator new(bytes);
}

/// @brief Preserve a null result on a failed nonthrowing request.
void* try_allocate(std::size_t bytes, std::size_t alignment) noexcept
{
    return alignment ? ::operator new(bytes, std::align_val_t{alignment}, std::nothrow)
                     : ::operator new(bytes, std::nothrow);
}

/// @brief Release through the matching CRT entry point for the supplied alignment.
void release(void* pointer, std::size_t alignment) noexcept
{
    if (alignment)
    {
        ::operator delete(pointer, std::align_val_t{alignment});
    }
    else
    {
        ::operator delete(pointer);
    }
}
} // namespace atlas::benchmarks::allocation_runtime
