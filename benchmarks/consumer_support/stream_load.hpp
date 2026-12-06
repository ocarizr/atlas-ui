/** @file @brief Bounded persistent loose-file traffic beside measured CPU consumers. */
#pragma once
#include <algorithm>
#include <atlas/streaming/asset_streamer.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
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
        directory_ = std::filesystem::temp_directory_path() /
                     ("atlas_consumer_load_" + std::to_string(identity));
        if (!std::filesystem::create_directory(directory_))
        {
            throw std::runtime_error{"cannot create isolated streamer workload"};
        }

        try
        {
            const std::vector<char> bytes(std::size_t{4} * 1024U * 1024U, 'q');
            std::ofstream file(directory_ / "source.bin", std::ios::binary);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.close();
            if (!file)
            {
                throw std::runtime_error{"cannot write streamer workload"};
            }

            auto ready = started_.get_future();
            producer_ = std::jthread{[this, &pool](const std::stop_token& stop)
                                     {
                                         run(pool, stop);
                                     }};
            if (ready.wait_for(std::chrono::seconds{10}) != std::future_status::ready)
            {
                throw std::runtime_error{"streamer workload startup timeout"};
            }

            ready.get();
        }
        catch (...)
        {
            stop();
            std::filesystem::remove_all(directory_);
            throw;
        }
    }

    /// @brief Join the producer before removing its authorized source, including on exceptions.
    ~stream_load()
    {
        stop();
        std::error_code ignored;
        std::filesystem::remove_all(directory_, ignored);
    }

    /// @brief Stop and inspect outside timing; all output reservations must be released.
    streaming::streamer_statistics finish()
    {
        stop();
        if (failure_)
        {
            std::rethrow_exception(failure_);
        }

        if (statistics_.resident_bytes != 0 || statistics_.pending != 0 ||
            statistics_.io_in_flight != 0 || completed_ == 0)
        {
            throw std::runtime_error{"streamer workload did not drain"};
        }

        return statistics_;
    }

    /// @brief Completed verified 256-KiB reads; inspect only after finish joins the producer.
    std::size_t completed() const
    {
        return completed_;
    }

    /// @brief High-priority submission-to-body latency over all policies, inspected after join.
    double urgent_us(double fraction) const
    {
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
        bool announced = false;
        try
        {
            streaming::streamer_limits limits;
            limits.max_pending_requests = 1;
            limits.max_read_bytes = read_bytes;
            limits.max_resident_bytes = read_bytes;
            streaming::asset_streamer source{
                pool, {{"load", streaming::loose_file_asset{directory_ / "source.bin"}}}, limits};
            while (!stop.stop_requested())
            {
                auto done = source.read(
                    {"load", (completed_ % 16) * read_bytes, read_bytes},
                    [](streaming::read_result result)
                    {
                        if (const auto* failure = std::get_if<std::exception_ptr>(&result))
                        {
                            std::rethrow_exception(*failure);
                        }

                        const auto& bytes =
                            *std::get<std::shared_ptr<const streaming::asset_bytes>>(result);
                        if (bytes.size() != read_bytes || !std::ranges::all_of(bytes,
                                                                               [](auto value)
                                                                               {
                                                                                   return value ==
                                                                                          'q';
                                                                               }))
                        {
                            throw std::runtime_error{"streamer workload bytes differ"};
                        }
                    });
                if (done.wait_for(std::chrono::seconds{10}) != std::future_status::ready)
                {
                    throw std::runtime_error{"streamer workload completion timeout"};
                }

                done.get();
                double latency = 0;

                /// @brief The external producer retains the result cell through its joined wait.
                struct urgent_input
                {
                    std::chrono::steady_clock::time_point submitted; ///< Includes submission cost.
                    double* result; ///< Exclusive worker output, read only after coordinator wait.
                };

                pool.dispatcher()
                    .with_options({.priority = jobs::job_priority::high})
                    .run({"consumer urgent", "benchmark"},
                         urgent_input{std::chrono::steady_clock::now(), &latency},
                         [](jobs::job_context&, urgent_input& input)
                         {
                             *input.result =
                                 std::chrono::duration<double, std::micro>{
                                     std::chrono::steady_clock::now() - input.submitted}
                                     .count();
                         })
                    .wait();
                urgent_.push_back(latency);
                ++completed_;
                if (!announced)
                {
                    started_.set_value();
                    announced = true;
                }
            }

            source.shutdown();
            statistics_ = source.statistics();
        }
        catch (...)
        {
            failure_ = std::current_exception();
            if (!announced)
            {
                started_.set_exception(failure_);
            }
        }
    }

    static constexpr std::size_t read_bytes = std::size_t{256} * 1024U; ///< Bounded reservation.
    std::filesystem::path directory_; ///< Unique scratch asset, never a repository fixture.
    std::promise<void> started_;      ///< First complete verified read releases benchmark startup.
    std::exception_ptr failure_;      ///< Published to the coordinator by the producer join.
    streaming::streamer_statistics statistics_{}; ///< Read only after joining.
    std::size_t completed_ = 0;  ///< Single producer owns the completed-read counter.
    std::vector<double> urgent_; ///< One raw high-priority arrival observation per completed read.
    std::jthread producer_;      ///< Last member joins before any borrowed member can be destroyed.
};
} // namespace atlas::benchmarks
