/**
 * @file
 * @brief Optional diagnostics and explicit failure reporting for checked operations.
 */
#pragma once
#include <atlas/diagnostics/logging.hpp>
#include <atlas/diagnostics/profiling.hpp>

#ifndef ATLAS_PROFILING_ENABLED
#ifdef NDEBUG
/// @brief Header-only consumers default to no instrumentation in release builds.
#define ATLAS_PROFILING_ENABLED 0
#else
/// @brief Header-only consumers default to instrumentation in debug builds.
#define ATLAS_PROFILING_ENABLED 1
#endif
#endif

namespace atlas::diagnostics
{
/// @brief Whether library profiling probes are compiled for this configuration.
inline constexpr bool instrumentation_enabled = ATLAS_PROFILING_ENABLED != 0;

/// @brief Immutable optional destinations retained by their owning library instance.
struct services
{
    std::shared_ptr<logger> log; ///< Optional structured logger; no implicit backend is created.
    std::shared_ptr<profiler> profile; ///< Optional bounded CPU capture, shared across subsystems.
};

/// @brief Record lifecycle/failure messages without changing library outcomes.
inline void write(const services& destinations, log_level level, std::string_view category,
                  std::string_view message) noexcept
{
    if (destinations.log)
    {
        (void)destinations.log->write(level, category, message);
    }
}

/// @brief Stable borrowed operation identity, separate from its optional capture destination.
struct operation_label
{
    std::string_view name;     ///< Operation name; its storage must outlive the scope.
    std::string_view category; ///< CPU grouping; its storage must outlive the scope.
};

/// @brief Measure one operation. Report a checked failure before leaving the scope.
class operation_measurement
{
  public:
    /// @brief Borrow the destinations, label storage and event metadata until destruction.
    operation_measurement(const services& destinations, operation_label label,
                          event_context context = {}) noexcept
        : destinations_(destinations), label_(label), context_(context)
    {
#if ATLAS_PROFILING_ENABLED
        if (destinations_.profile && destinations_.profile->enabled())
        {
            start_ = profiler::clock::now();
        }
#endif
    }

    /// @brief Mark the operation as failed. Multiple reports produce one observation.
    void fail() noexcept
    {
        failed_ = true;
    }

    /// @brief Avoid measuring an inactive legacy scope.
    [[nodiscard]] bool observed() const noexcept
    {
        return destinations_.log || (instrumentation_enabled && destinations_.profile &&
                                     destinations_.profile->enabled());
    }

    /// @brief Publish the final outcome independently to each enabled destination.
    ~operation_measurement()
    {
        if (failed_)
        {
            write(destinations_, log_level::error, label_.category, label_.name);
        }

#if ATLAS_PROFILING_ENABLED
        if (destinations_.profile && destinations_.profile->enabled())
        {
            context_.result = failed_ ? "failed" : "succeeded";
            (void)destinations_.profile->duration(label_.name, label_.category, start_,
                                                  profiler::clock::now(), context_);
        }
#endif
    }

    operation_measurement(const operation_measurement&) = delete; ///< Unique observation.
    operation_measurement& operator=(const operation_measurement&) = delete; ///< No reassignment.
  private:
    const services& destinations_;                         ///< Borrowed optional endpoints.
    operation_label label_;                                ///< Stable names for the operation.
    [[maybe_unused]] profiler::clock::time_point start_{}; ///< Set for enabled capture only.
    [[maybe_unused]] event_context context_; ///< Metadata retained through scope exit.
    bool failed_ = false;                    ///< Explicit terminal status.
};
} // namespace atlas::diagnostics
