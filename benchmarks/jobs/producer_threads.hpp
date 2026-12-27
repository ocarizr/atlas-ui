/** @file @brief Shared lifetime for producer loops alternating a start and finish barrier. */
#pragma once
#include <barrier>
#include <thread>
#include <vector>

namespace atlas::jobs::workloads
{
/// @brief Join even a partially started set before its borrowed data is released.
class producer_threads
{
  public:
    /// @brief Keep the fixed participant count and coordinator-owned stop flag.
    producer_threads(std::barrier<>& start, bool& stopping, std::size_t count) noexcept
        : start_{start}, stopping_{stopping}, count_{count}
    {
    }

    /// @brief Start each origin after all shared input storage is ready.
    template <class Function> void launch(Function run)
    {
        workers_.reserve(count_);
        for (std::size_t index = 0; index < count_; ++index)
        {
            workers_.emplace_back(run, index);
        }
    }

    /// @brief Wake idle producers and unregister missing slots before the last start barrier.
    ~producer_threads()
    {
        stopping_ = true;
        for (auto missing = workers_.size(); missing < count_; ++missing)
        {
            start_.arrive_and_drop();
        }

        start_.arrive_and_wait();
    }

  private:
    std::barrier<>& start_;             ///< Outlives all producer loops.
    bool& stopping_;                    ///< Published through the final barrier.
    std::size_t count_;                 ///< Expected producers, excluding the coordinator.
    std::vector<std::jthread> workers_; ///< Destroyed first, joining all producers.
};
} // namespace atlas::jobs::workloads
