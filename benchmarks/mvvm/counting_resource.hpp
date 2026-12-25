/** @file @brief Deterministic rejection for the exception-enabled MVVM and scripting tests. */
#pragma once
#include "allocation_census.hpp"

namespace atlas::mvvm::benchmarks
{
/// @brief Inject an allocation failure while keeping earlier allocations releasable.
class counting_resource final : public allocation_census
{
  public:
    bool reject = false; ///< Fail the next and all subsequent allocations until cleared.

  private:
    /// @brief Exercise the normal PMR failure contract in the test harness.
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        if (reject)
        {
            throw std::bad_alloc();
        }

        return allocation_census::do_allocate(bytes, alignment);
    }
};
} // namespace atlas::mvvm::benchmarks
