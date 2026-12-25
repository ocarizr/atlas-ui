/**
 * @file
 * @brief Behavioral coverage for logging lifecycle with isolated scenario ownership and cleanup.
 */

#include <atlas/diagnostics/logging.hpp>
#include <gtest/gtest.h>

#include <semaphore>
#include <thread>
#include <vector>

namespace atlas::diagnostics::tests
{
/// @brief Scenario state for counting output, isolated per test and released through RAII.
class counting_output : public log_output
{
  public:
    /// @brief Record or deliberately fail output as selected by this isolated logging scenario.
    bool append(std::string_view) noexcept override
    {
        ++writes;
        return true;
    }

    /// @brief Acknowledge or deliberately fail the scenario's controlled output flush.
    bool flush() noexcept override
    {
        return true;
    }

    /// @brief Scenario-owned writes used to observe behavior and cleanup without sharing mutable
    /// state between tests.
    int writes{0};
};

/// @brief Verify bounded overflow drops old records without blocking producers.
TEST(logging_lifecycle_tests, bounded_overflow_drops_old_records_without_blocking_producers)
{
    /// @brief Scenario state for gated output, isolated per test and released through RAII.
    class gated_output final : public counting_output
    {
      public:
        /// @brief Record or deliberately fail output as selected by this isolated logging scenario.
        bool append(std::string_view text) noexcept override
        {
            if (writes == 0)
            {
                started.release();
                released.acquire();
            }

            delivered.append(text);
            return counting_output::append(text);
        }

        std::string delivered; ///< Accepted text in output order.
        /// @brief Scenario-owned started used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::binary_semaphore started{0};
        /// @brief Scenario-owned released used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::binary_semaphore released{0};
    };

    auto output = std::make_shared<gated_output>();
    logging_options options;
    options.queue_capacity = 2;
    logger log{options, output};

    /// @brief Scenario state for cleanup, isolated per test and released through RAII.
    struct cleanup
    {
        /// @brief Scenario-owned output used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::shared_ptr<gated_output> output;

        /// @brief Release cleanup resources and complete its scoped cleanup.
        ~cleanup()
        {
            output->released.release();
        }
    };

    {
        cleanup release{output};
        EXPECT_TRUE(log.write(log_level::info, "test", "first"));
        EXPECT_TRUE(output->started.try_acquire_for(std::chrono::seconds{3}));
        for (int index = 0; index < 18; ++index)
        {
            EXPECT_TRUE(log.write(log_level::info, "test", "evicted"));
        }

        EXPECT_TRUE(log.write(log_level::info, "test", "penultimate"));
        EXPECT_TRUE(log.write(log_level::info, "test", "final"));

        EXPECT_EQ(log.statistics().dropped, 18U);
    }
    EXPECT_TRUE(log.flush());
    EXPECT_EQ(output->writes, 3);
    EXPECT_EQ(output->delivered.find("evicted"), std::string::npos);
    EXPECT_LT(output->delivered.find("first"), output->delivered.find("penultimate"));
    EXPECT_LT(output->delivered.find("penultimate"), output->delivered.find("final"));
    EXPECT_NE(output->delivered.find("final"), std::string::npos);
    EXPECT_EQ(log.statistics().written, 3U);
}

/// @brief Verify destruction drains concurrent producers and joins the backend.
TEST(logging_lifecycle_tests, destruction_drains_concurrent_producers_and_joins_the_backend)
{
    auto output = std::make_shared<counting_output>();
    {
        logger log{{}, output};
        std::vector<std::jthread> producers;
        producers.reserve(4);
        for (int thread = 0; thread < 4; ++thread)
        {
            producers.emplace_back(
                [&]
                {
                    for (int item = 0; item < 32; ++item)
                    {
                        EXPECT_TRUE(log.write(log_level::info, "test", "message"));
                    }
                });
        }

        producers.clear();
    }
    EXPECT_EQ(output->writes, 128);
}

/// @brief Verify output reentrancy is rejected without deadlocking.
TEST(logging_lifecycle_tests, output_reentrancy_is_rejected_without_deadlocking)
{
    /// @brief Scenario state for reentrant output, isolated per test and released through RAII.
    class reentrant_output final : public counting_output
    {
      public:
        /// @brief Record or deliberately fail output as selected by this isolated logging scenario.
        bool append(std::string_view text) noexcept override
        {
            EXPECT_FALSE(log->write(log_level::info, "test", "recursive"));
            EXPECT_FALSE(log->flush());
            EXPECT_EQ(log->statistics().errors, 2U);
            return counting_output::append(text);
        }

        /// @brief Scenario-owned log used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        logger* log{nullptr};
    };

    auto output = std::make_shared<reentrant_output>();
    logger log{{}, output};
    output->log = &log;
    log.write(log_level::info, "test", "outer");
    (void)log.flush();
    EXPECT_EQ(output->writes, 1);
    EXPECT_EQ(log.statistics().errors, 2U);
}

/// @brief An unrelated worker retired by a callback must drain and close admission before release.
TEST(logging_lifecycle_tests, output_can_retire_an_independent_logger)
{
    /// @brief Model an output that owns an independent backend with no callbacks to its parent.
    class retiring_output final : public counting_output
    {
      public:
        /// @brief Orderly retirement must remain possible during delivery to the outer sink.
        bool append(std::string_view) noexcept override
        {
            worker.shutdown();
            return true;
        }

        std::shared_ptr<counting_output> destination =
            std::make_shared<counting_output>(); ///< Observe after join.
        logger worker{{}, destination};          ///< Independent asynchronous queue.
    };

    auto output = std::make_shared<retiring_output>();
    logging_options options;
    options.asynchronous = false;
    logger log{options, output};
    ASSERT_TRUE(output->worker.write(log_level::info, "test", "before"));
    ASSERT_TRUE(log.write(log_level::info, "test", "retire"));
    ASSERT_FALSE(output->worker.write(log_level::info, "test", "after"));
    EXPECT_EQ(output->destination->writes, 1);
}

/// @brief Verify record and category limits fail observably.
TEST(logging_lifecycle_tests, record_and_category_limits_fail_observably)
{
    logging_options options;
    options.max_message_bytes = 4;
    options.max_categories = 1;
    logger log{options, std::make_shared<counting_output>()};
    EXPECT_FALSE(log.write(log_level::info, "test", "large"));
    EXPECT_TRUE(log.write(log_level::info, "test", "ok"));
    EXPECT_FALSE(log.write(log_level::info, "other", "ok"));
    EXPECT_EQ(log.statistics().errors, 2U);
}

/// @brief Verify producers do not wait for external io during flush.
TEST(logging_lifecycle_tests, producers_do_not_wait_for_external_io_during_flush)
{
    /// @brief Scenario state for slow flush, isolated per test and released through RAII.
    class slow_flush final : public counting_output
    {
      public:
        /// @brief Acknowledge or deliberately fail the scenario's controlled output flush.
        bool flush() noexcept override
        {
            if (first)
            {
                first = false;
                started.release();
                released.acquire();
            }

            return true;
        }

        /// @brief Scenario-owned first used to observe behavior and cleanup without sharing mutable
        /// state between tests.
        bool first{true};
        /// @brief Scenario-owned started used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::binary_semaphore started{0};
        /// @brief Scenario-owned released used to observe behavior and cleanup without sharing
        /// mutable state between tests.
        std::binary_semaphore released{0};
    };

    auto output = std::make_shared<slow_flush>();
    logger log{{}, output};
    bool flushed = false;
    bool written = true;
    std::binary_semaphore complete{0};
    std::jthread flushing{[&]
                          {
                              flushed = log.flush();
                          }};
    EXPECT_TRUE(output->started.try_acquire_for(std::chrono::seconds{3}));
    std::jthread writing{[&]
                         {
                             written = log.write(log_level::info, "test", "during flush");
                             complete.release();
                         }};
    const auto ready = complete.try_acquire_for(std::chrono::seconds{3});
    output->released.release();
    writing.join();
    flushing.join();
    EXPECT_TRUE(ready);
    EXPECT_FALSE(written);
    EXPECT_TRUE(flushed);
    EXPECT_EQ(log.statistics().dropped, 1U);
}
} // namespace atlas::diagnostics::tests
