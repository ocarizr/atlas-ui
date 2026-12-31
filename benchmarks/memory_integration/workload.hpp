/** @file @brief Identical retained memory reads for independent latency and ownership probes. */
#pragma once
#include <array>
#include <atlas/diagnostics/services.hpp>
#include <atlas/memory/runtime_resource.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <cstdio>

namespace atlas::memory::benchmarks
{
/// @brief Fixed read size, retained batch depth and worker count for one measurement.
struct workload
{
    std::size_t bytes;   ///< One immutable source and the size of each independent copy.
    std::size_t width;   ///< Reads submitted before joining the first delivery.
    std::size_t workers; ///< Shared CPU workers.
};

/// @brief Vary retained depth first, then worker count at the same byte budget.
inline constexpr std::array cases{workload{4096, 1, 1},    workload{4096, 16, 1},
                                  workload{4096, 16, 4},   workload{262144, 1, 1},
                                  workload{262144, 16, 1}, workload{262144, 16, 4}};

/// @brief The coordinator retains all results until every delivery has retired.
class session
{
  public:
    /// @brief Keep source and scheduler ownership separate from the injected output allocator.
    session(workload shape, bool counters, const diagnostics::services& sinks)
        : shape_{shape}, storage{make_runtime_resource({counters})},
          input_{std::make_shared<const streaming::asset_bytes>(shape.bytes, std::uint8_t{37})},
          pool_{shape.workers}, source{pool_,
                                       {{"data", streaming::memory_asset{input_}}},
                                       {.max_read_bytes = shape.bytes,
                                        .max_pending_requests = shape.width,
                                        .max_resident_bytes = shape.width * shape.bytes},
                                       storage,
                                       sinks}
    {
    }

    /// @brief Distinct fixed slots outlive the streamer even on partial admission.
    bool read_batch()
    {
        std::array<streaming::read_ticket, 16> tickets;
        if (!source.valid() || shape_.width > tickets.size())
        {
            return false;
        }

        for (std::size_t i = 0; i < shape_.width; ++i)
        {
            tickets[i] = source.read({"data", 0, shape_.bytes},
                                     [this, i](const streaming::read_result& result)
                                     {
                                         if (const auto* data = std::get_if<payload>(&result))
                                         {
                                             outputs_[i] = *data;
                                         }
                                     });
        }

        bool ok = true;
        for (std::size_t i = 0; i < shape_.width; ++i)
        {
            const auto outcome = tickets[i].get();
            ok = ok && outcome.delivered() && !outcome.failure;
        }

        pool_.wait_idle();
        return ok;
    }

    /// @brief Compare every byte and the exact quota after the timed interval.
    bool verify() const
    {
        const auto stats = source.statistics();
        const auto budget = shape_.width * shape_.bytes;
        if (stats.pending || stats.resident_bytes != budget || stats.peak_resident_bytes != budget)
        {
            return false;
        }

        for (std::size_t i = 0; i < shape_.width; ++i)
        {
            const auto& output = outputs_[i];
            if (!output || output == input_ || *output != *input_)
            {
                return false;
            }
        }

        return true;
    }

    /// @brief Retire all consumers before another wave can use their admission budget.
    bool release()
    {
        outputs_ = {};
        return source.statistics().resident_bytes == 0 &&
               !storage->statistics().live_requested_bytes;
    }

    /// @brief A full retained batch must reject even one more byte before publication.
    bool reject_extra()
    {
        const auto denied = source.try_read({"data", 0, 1},
                                            [](const streaming::read_result&)
                                            {
                                            });
        return denied.error_if() && *denied.error_if() == streaming::admission_errc::resident_limit;
    }

    /// @brief Cancellation before acquisition must not charge the output resource.
    bool cancel()
    {
        std::stop_source stop;
        stop.request_stop();
        const auto result = source
                                .read({"data", 0, shape_.bytes},
                                      [](const streaming::read_result&)
                                      {
                                      },
                                      {.cancellation = stop.get_token()})
                                .get();
        pool_.wait_idle();
        const auto stats = source.statistics();
        return result.delivered() && result.failure == streaming::read_errc::cancelled &&
               !stats.pending && !stats.resident_bytes;
    }

    /// @brief Observe only successful requests routed through the payload provider.
    allocation_statistics statistics() const
    {
        return storage->statistics();
    }

    /// @brief Join in dependency order while the last consumers still own their payloads.
    bool drain()
    {
        const auto stopped = source.shutdown();
        pool_.shutdown();
        return stopped && verify();
    }

  private:
    using payload = std::shared_ptr<const streaming::asset_bytes>; ///< Immutable consumer lease.
    workload shape_;                           ///< Fixed dimensions for this service lifetime.
    std::shared_ptr<runtime_resource> storage; ///< Only exact output requests use this resource.
    payload input_;                     ///< Shared source excluded from checked output accounting.
    std::array<payload, 16> outputs_{}; ///< Each callback writes one exclusive element.
    jobs::job_system pool_;             ///< Drained after storage operations.
    streaming::asset_streamer source;   ///< Last constructed, first destroyed.
};

/// @brief Exercise active instrumentation only in builds that compile the probes.
template <class Run> int run_cases(Run run)
{
    for (const auto shape : cases)
    {
        for (const auto capture : {false, true})
        {
            if (capture && !diagnostics::instrumentation_enabled)
            {
                continue;
            }

            const diagnostics::services sinks{
                {},
                capture ? std::make_shared<diagnostics::profiler>(diagnostics::profiling_options{
                              true, 16384, std::size_t{8} * 1024U * 1024U, 1})
                        : nullptr};
            if (!run(shape, sinks))
            {
                std::fprintf(stderr, "Read study failed: bytes=%zu width=%zu capture=%d\n",
                             shape.bytes, shape.width, static_cast<int>(capture));
                return 1;
            }

            if (sinks.profile)
            {
                const auto stats = sinks.profile->statistics();
                if (!stats.recorded || stats.dropped || stats.errors)
                {
                    std::fputs("Incomplete streamer capture\n", stderr);
                    return 1;
                }
            }
        }
    }

    return 0;
}
} // namespace atlas::memory::benchmarks
