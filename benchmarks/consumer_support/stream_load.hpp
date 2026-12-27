/** @file @brief Bounded persistent loose-file traffic beside measured CPU consumers. */
#pragma once
#include <algorithm>
#include <atlas/streaming/asset_streamer.hpp>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <thread>

namespace atlas::benchmarks
{
/// @brief Own the scratch asset until the producer and streamer have completely drained.
class stream_load
{
  public:
    /// @brief Start one external producer; neither I/O nor future waits occupy CPU workers.
    explicit stream_load(jobs::job_system& pool)
    {
        const auto identity = std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code error;
        const auto temp = std::filesystem::temp_directory_path(error);
        if (error)
        {
            return;
        }

        const auto candidate = temp / ("atlas_consumer_load_" + std::to_string(identity));
        if (!std::filesystem::create_directory(candidate, error))
        {
            return;
        }

        directory_ = candidate;
        const std::vector<char> bytes(std::size_t{4} * 1024U * 1024U, 'q');
        std::ofstream file(directory_ / "source.bin", std::ios::binary);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        file.close();
        if (!file)
        {
            return;
        }

        auto ready = started_.get_future();
        producer_ = std::jthread{[this, &pool](const std::stop_token& stop)
                                 {
                                     run(pool, stop);
                                 }};
        ready_ =
            ready.wait_for(std::chrono::seconds{10}) == std::future_status::ready && ready.get();
        if (!ready_)
        {
            stop();
        }
    }

    /// @brief Only run measured samples after the first verified load and urgent dispatch.
    [[nodiscard]] bool ready() const noexcept
    {
        return ready_;
    }

    /// @brief Join the producer before removing only the source created by this instance.
    ~stream_load()
    {
        stop();
        std::error_code ignored;
        if (!directory_.empty())
        {
            std::filesystem::remove_all(directory_, ignored);
        }
    }

    /// @brief Stop and inspect outside timing; all output reservations must be released.
    [[nodiscard]] bool finish(streaming::streamer_statistics& output)
    {
        stop();
        if (!ready_ || !completed_cleanly_ || statistics_.resident_bytes != 0 ||
            statistics_.pending != 0 || statistics_.io_in_flight != 0 || completed_ == 0)
        {
            return false;
        }

        output = statistics_;
        return true;
    }

    /// @brief Completed verified 256-KiB reads; inspect only after finish joins the producer.
    std::size_t completed() const
    {
        return completed_;
    }

    /// @brief High-priority submission-to-body latency over all policies, inspected after join.
    double urgent_us(double fraction) const
    {
        if (urgent_.empty() || !(fraction > 0 && fraction <= 1))
        {
            return 0;
        }

        auto values = urgent_;
        std::ranges::sort(values);
        return values.at(static_cast<std::size_t>(std::ceil(fraction * double(values.size()))) - 1);
    }

  private:
    /// @brief Idempotent join before borrowed state or temporary files can retire.
    void stop()
    {
        if (producer_.joinable())
        {
            producer_.request_stop();
            producer_.join();
        }
    }

    /// @brief One outstanding read, warm cached file pages, explicit sequential offset rotation.
    void run(jobs::job_system& pool, const std::stop_token& stop)
    {
        completed_cleanly_ = produce(pool, stop);
        if (completed_ == 0)
        {
            started_.set_value(false);
        }
    }

    /// @brief Publish readiness only after both delivery and CPU work succeed.
    bool produce(jobs::job_system& pool, const std::stop_token& stop)
    {
        streaming::streamer_limits limits;
        limits.max_pending_requests = 1;
        limits.max_read_bytes = read_bytes;
        limits.max_resident_bytes = read_bytes;
        streaming::asset_streamer source{
            pool, {{"load", streaming::loose_file_asset{directory_ / "source.bin"}}}, limits};
        while (!stop.stop_requested())
        {
            auto request = source.try_read(
                {"load", (completed_ % 16) * read_bytes, read_bytes},
                [](streaming::read_result result) noexcept
                {
                    const auto* bytes =
                        std::get_if<std::shared_ptr<const streaming::asset_bytes>>(&result);
                    if (!bytes || !*bytes || (*bytes)->size() != read_bytes ||
                        !std::ranges::all_of(**bytes,
                                             [](auto value)
                                             {
                                                 return value == 'q';
                                             }))
                    {
                        return jobs::job_result::failure(
                            jobs::job_failure{jobs::job_errc::callback_failed});
                    }

                    return jobs::job_result::success();
                });
            auto* done = request.value_if();
            if (!done || !done->wait_for(std::chrono::seconds{10}))
            {
                return false;
            }

            const auto outcome = done->get();
            if (!outcome.delivered() || outcome.failure)
            {
                return false;
            }

            double latency = 0;

            /// @brief The external producer retains the result cell through its joined wait.
            struct urgent_input
            {
                std::chrono::steady_clock::time_point submitted; ///< Includes submission cost.
                double* result; ///< Exclusive worker output, read only after coordinator wait.
            };

            const auto urgent =
                pool.dispatcher()
                    .with_options({.priority = jobs::job_priority::high})
                    .try_run({"consumer urgent", "benchmark"},
                             urgent_input{std::chrono::steady_clock::now(), &latency},
                             [](jobs::job_context&, urgent_input& input)
                             {
                                 *input.result =
                                     std::chrono::duration<double, std::micro>{
                                         std::chrono::steady_clock::now() - input.submitted}
                                         .count();
                             })
                    .wait_result();
            if (!urgent.has_value())
            {
                return false;
            }

            urgent_.push_back(latency);
            ++completed_;
            if (completed_ == 1)
            {
                started_.set_value(true);
            }
        }

        source.shutdown();
        statistics_ = source.statistics();
        return true;
    }

    static constexpr std::size_t read_bytes = std::size_t{256} * 1024U; ///< Bounded reservation.
    std::filesystem::path directory_; ///< Unique scratch asset, never a repository fixture.
    std::promise<bool> started_;      ///< First complete verified read releases benchmark startup.
    bool ready_ = false;              ///< Inspected only by the coordinator.
    bool completed_cleanly_ = false;  ///< Published to the coordinator by the producer join.
    streaming::streamer_statistics statistics_{}; ///< Read only after joining.
    std::size_t completed_ = 0;  ///< Single producer owns the completed-read counter.
    std::vector<double> urgent_; ///< One raw high-priority arrival observation per completed read.
    std::jthread producer_;      ///< Last member joins before any borrowed member can be destroyed.
};
} // namespace atlas::benchmarks
