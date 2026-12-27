/** @file @brief Ready work avoids stop-token wait registration on persistent workers. */
#include "job_system_fixture.hpp"

namespace atlas::jobs::tests
{
/// @brief Open controlled work and join its worker before any fixture signals are destroyed.
class worker_wait_tests : public testing::Test
{
  protected:
    /// @brief Select one profiled worker so FIFO execution determines the sampled wait count.
    static job_system_options options()
    {
        job_system_options result;
        result.worker_count = 1;
        result.profile_scheduler = true;
        return result;
    }

    void TearDown() override
    {
        gate.open();
        pool.shutdown();
    } ///< Release before joining, including after a failed assertion or submission rejection.

    signal_gate gate;           ///< Fixture-owned release survives every borrowed test input.
    job_system pool{options()}; ///< Worker joins while gate and test-owned shared signals live.
};

/// @brief A queued wave must not repeatedly enter condition-variable/stop-token wait machinery.
TEST_F(worker_wait_tests, ready_fifo_wave_does_not_register_additional_waits)
{
    /// @brief Owned entry signal and fixture-borrowed release gate survive early test exit.
    struct input
    {
        signal_gate* gate; ///< Remains alive until fixture teardown drains the pool.
        std::shared_ptr<std::promise<void>> entered; ///< Retained if the coordinator times out.
    };

    auto entered = std::make_shared<std::promise<void>>();
    auto started = entered->get_future();
    (void)pool.dispatcher().run("hold", input{&gate, entered},
                                [](job_context&, input& data)
                                {
                                    data.entered->set_value();
                                    data.gate->wait();
                                });
    ASSERT_EQ(started.wait_for(std::chrono::seconds{3}), std::future_status::ready);
    const auto before = pool.profile_report().worker_wait_calls;

    /// @brief Each queued body retains its output until the controlled FIFO wave drains.
    struct observation
    {
        job_system* pool;       ///< Fixture lifetime includes every admitted body.
        std::uint64_t calls{0}; ///< Last FIFO body samples before the next worker park.
    };

    const auto observed = std::make_shared<observation>(&pool);
    task_handle last;
    for (int index = 0; index < 32; ++index)
    {
        last = pool.dispatcher().run("queued", observed,
                                     [](job_context&, auto& data)
                                     {
                                         data->calls =
                                             data->pool->profile_report().worker_wait_calls;
                                     });
    }

    gate.open();
    EXPECT_TRUE(last.wait_result().has_value());
    EXPECT_EQ(observed->calls, before);
}
} // namespace atlas::jobs::tests
