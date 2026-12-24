/**
 * @file
 * @brief Preserve unwinding diagnostics for legacy operations during migration.
 */
#pragma once
#include <atlas/diagnostics/services.hpp>
#include <exception>

namespace atlas::diagnostics
{
/// @brief Observe unwinding in legacy callers. Checked callers use operation_measurement directly.
class operation_scope
{
  public:
    /// @brief Destinations and label storage must outlive the measured operation.
    operation_scope(const services& destinations, operation_label label,
                    event_context context = {}) noexcept
        : measurement_(destinations, label, context)
    {
        if (measurement_.observed())
        {
            sample_depth();
        }
    }

  private:
    /// @brief Sample the active unwinding depth only for observed operations.
    void sample_depth() noexcept
    {
        exceptions_ = std::uncaught_exceptions();
    }

  public:
    /// @brief Report only failures originating inside this scope.
    ~operation_scope()
    {
        if (measurement_.observed())
        {
            const auto initial = exceptions_;
            sample_depth();
            if (exceptions_ > initial)
            {
                measurement_.fail();
            }
        }
    }

    operation_scope(const operation_scope&) = delete; ///< One scope emits at most one interval.
    operation_scope& operator=(const operation_scope&) = delete; ///< Scope ownership is unique.
  private:
    operation_measurement measurement_; ///< Shared reporting and timing policy.
    int exceptions_ = 0;                ///< Initial and final unwind depth.
};
} // namespace atlas::diagnostics
