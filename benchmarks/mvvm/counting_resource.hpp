/** @file @brief Count actual PMR allocations alongside an explicit reservation budget. */
#pragma once
#include "allocation_census.hpp"

namespace atlas::mvvm::benchmarks
{
/// @brief Reject a storage reservation while keeping earlier allocations releasable.
class counting_resource final : public allocation_census
{
  public:
    bool reject = false; ///< Fail the next and all subsequent allocations until cleared.

    /// @brief Refuse a requested reservation before any PMR container is changed.
    bool admit(std::size_t) const noexcept
    {
        return !reject;
    }
};
} // namespace atlas::mvvm::benchmarks
