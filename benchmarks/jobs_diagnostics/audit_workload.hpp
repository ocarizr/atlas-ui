/** @file @brief Equal-output diamonds for dependency, capture and notification accounting. */
#pragma once
#include <array>
#include <atlas/jobs/job_system.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <semaphore>

namespace atlas::jobs_diagnostics::benchmarks
{
/// @brief The same fan-out and fan-in can have different ownership paths.
enum class path : std::uint8_t
{
    direct,    ///< Pointer-sized explicit inputs.
    owned,     ///< A 256-byte inline array in each job input.
    callbacks, ///< Completion delivery on the submitting thread.
    graph      ///< A sealed execution snapshot.
};

/// @brief Select one scheduling path and optional terminal destinations.
struct scenario
{
    const char* name;       ///< Stable report name.
    path kind;              ///< Submission API.
    bool logging = false;   ///< Synchronous counting sink.
    bool profiling = false; ///< Bounded two-event capture per direct task.
};

/// @brief Keep diagnostics comparisons on identical direct tasks.
inline constexpr std::array scenarios{
    scenario{"direct", path::direct},          scenario{"owned", path::owned},
    scenario{"callbacks", path::callbacks},    scenario{"graph", path::graph},
    scenario{"log", path::direct, true},       scenario{"profile", path::direct, false, true},
    scenario{"both", path::direct, true, true}};

/// @brief One root, W independent leaves and one join, with two edges per leaf.
class diamond
{
  public:
    /// @brief Hold the root only in the allocation study. Timing uses unrestricted execution.
    explicit diamond(std::size_t width, bool hold) : width_{width}, hold_{hold}
    {
    }

    /// @brief Keep all results alive through the idle checkpoint.
    bool submit(jobs::job_system& pool, path kind)
    {
        if (width_ > leaves_.size())
        {
            return false;
        }

        if (kind == path::graph)
        {
            return submit_graph(pool);
        }

        const auto client = pool.dispatcher();
        root_ = client.try_run("root", this,
                               [](jobs::job_context&, diamond*& batch)
                               {
                                   batch->start();
                               });
        if (!root_.admission().has_value())
        {
            return false;
        }

        for (std::size_t i = 0; i < width_; ++i)
        {
            leaves_[i] = submit_leaf(client, kind);
            if (!leaves_[i].admission().has_value())
            {
                return false;
            }
        }

        join_ = client.try_fence("join", std::span{leaves_}.first(width_));
        return join_.admission().has_value();
    }

    /// @brief Snapshot only when the root holds all successors pending.
    bool pending()
    {
        return entered_.try_acquire_for(std::chrono::seconds{5});
    }

    /// @brief Always unblock admitted work before draining, including partial submission.
    bool finish(jobs::job_system& pool, path kind)
    {
        if (hold_)
        {
            release_.release();
        }

        const auto idle = pool.try_wait_idle();
        const auto result = kind == path::graph ? pool.wait_result(graph_) : join_.wait_result();
        return idle.has_value() && result.has_value() && count_.load() == width_;
    }

  private:
    /// @brief Capture size exceeds the dispatcher's inline binding threshold.
    struct large_input
    {
        diamond* batch;                       ///< Borrowed until all work drains.
        std::array<std::uint8_t, 256> data{}; ///< Owned by the task.
    };

    /// @brief The coordinator owns the release signal through pool idle.
    void start()
    {
        if (hold_)
        {
            entered_.release();
            release_.acquire();
        }
    }

    /// @brief Only input storage or the completion path changes between leaf variants.
    jobs::task_handle submit_leaf(const jobs::job_dispatcher& client, path kind)
    {
        if (kind == path::callbacks)
        {
            return client.callbacks().on_complete(
                root_, "leaf", this,
                [](jobs::job_context&, const jobs::task_handle&, diamond*& batch)
                {
                    ++batch->count_;
                });
        }

        if (kind == path::owned)
        {
            return client.try_after(root_, "leaf", large_input{this, {1}},
                                    [](jobs::job_context&, large_input& input)
                                    {
                                        input.batch->count_.fetch_add(input.data.front());
                                    });
        }

        return client.try_after(root_, "leaf", this,
                                [](jobs::job_context&, diamond*& batch)
                                {
                                    ++batch->count_;
                                });
    }

    /// @brief Builder allocations contribute to the peak but retire before pending measurement.
    bool submit_graph(jobs::job_system& pool)
    {
        jobs::job_graph builder;
        const auto root = builder.add("root",
                                      [this]
                                      {
                                          start();
                                      });
        const auto join = builder.add("join",
                                      []
                                      {
                                      });
        for (std::size_t i = 0; i < width_; ++i)
        {
            const auto leaf = builder.add("leaf",
                                          [this]
                                          {
                                              ++count_;
                                          });
            if (!builder.precedes(root, leaf).has_value() ||
                !builder.precedes(leaf, join).has_value())
            {
                return false;
            }
        }

        graph_ = pool.submit_graph(builder);
        return graph_.admission().has_value();
    }

    const std::size_t width_;                       ///< Number of independent leaves.
    const bool hold_;                               ///< Enable the controlled census checkpoint.
    std::binary_semaphore entered_{0}, release_{0}; ///< One root and one coordinator.
    std::atomic<std::size_t> count_{0};             ///< Sum of all leaf contributions.
    jobs::task_handle root_, join_;                 ///< Direct terminal results.
    std::array<jobs::task_handle, 64> leaves_{};    ///< Client storage outside heap counts.
    jobs::graph_handle graph_;                      ///< One shared execution for the sealed case.
};
} // namespace atlas::jobs_diagnostics::benchmarks
