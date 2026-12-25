/** @file @brief Consumer range overrides preserve outputs, worker execution and cleanup. */
#include "subtree_test_support.hpp"
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/frame_executor.hpp>
#include <atlas/ui/paint_engine.hpp>
#include <gtest/gtest.h>
#include <numeric>
#include <thread>

namespace atlas::ui::tests
{
/// @brief A scheduled single-task phase preserves the coarse callback boundaries.
TEST(consumer_range_policy, single_task_phase_keeps_worker_context_and_chunks)
{
    jobs::job_system pool{2};
    frame_limits limits;
    limits.min_parallel_items = 1;
    limits.grain = 3;
    limits.max_chunks = 4;
    limits.assignment = jobs::range_execution::single_task;
    frame_executor phases{pool.dispatcher(), limits};

    /// @brief Each input records owner identity and its stable original index.
    struct input_value
    {
        std::thread::id owner; ///< Caller thread must never execute scheduled callbacks.
        int value;             ///< Exact disjoint coverage and original range offset.
    };

    std::vector<input_value> input(37);
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        input[i] = {std::this_thread::get_id(), static_cast<int>(i)};
    }

    phases.begin_frame(1);
    const auto result =
        phases.run_phase<int>("single", std::span<const input_value>{input},
                              [](const phase_range<input_value, int>& range)
                              {
                                  EXPECT_LE(range.inputs.size(), 10U);
                                  EXPECT_NE(std::this_thread::get_id(), range.inputs.front().owner);
                                  for (std::size_t i = 0; i < range.inputs.size(); ++i)
                                  {
                                      range.outputs[i] =
                                          range.inputs[i].value + static_cast<int>(range.first + i);
                                  }
                              });
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        EXPECT_EQ(result.values()[i], 2 * i);
    }

    EXPECT_EQ(phases.statistics().admitted_jobs, 1U);
    phases.end_frame();
}

/// @brief Real subtree layout and ordered tessellation match coordinator references.
TEST(consumer_range_policy, scheduled_layout_and_paint_match_serial)
{
    jobs::job_system pool{2};
    element_tree tree;
    const auto root = append_subtree_scenario(tree);
    for (int i = 0; i < 8; ++i)
    {
        const auto leaf = tree.create(root);
        layout_style size;
        size.intrinsic = {4, 4};
        tree.set_layout(leaf, size);
        paint_style visual;
        visual.fill = true;
        tree.set_paint(leaf, visual);
    }

    tree.set_viewport({0, 0, 500, 400});
    const auto input = tree.snapshot();
    layout_engine serial{pool.dispatcher(), {65536, 1, 1, 1}};
    layout_limits limits{65536, 1, 4, 1};
    limits.assignment = jobs::range_execution::single_task;
    layout_engine measured{pool.dispatcher(), limits};
    const auto reference = serial.calculate(input);
    const auto actual = measured.calculate(input);
    EXPECT_TRUE(std::ranges::equal(actual.items(), reference.items()));
    EXPECT_EQ(measured.statistics().admitted_jobs, 1U);
    EXPECT_GT(measured.statistics().subtree_ranges, 1U);

    paint_engine serial_paint{pool.dispatcher()};
    paint_limits paint_policy{65536, 1, 4, paint_execution::chunks};
    paint_policy.assignment = jobs::range_execution::single_task;
    paint_engine scheduled_paint{pool.dispatcher(), paint_policy};
    const auto expected = serial_paint.calculate(input, reference);
    const auto painted = scheduled_paint.calculate(input, actual);
    EXPECT_TRUE(std::ranges::equal(painted.quads(), expected.quads()));
    EXPECT_EQ(scheduled_paint.statistics().admitted_jobs, 1U);
}

/// @brief Failure suppresses later callback ranges and never publishes a partial phase output.
TEST(consumer_range_policy, single_task_failure_stops_ranges_and_recovers_next_frame)
{
    jobs::job_system pool{1};
    frame_limits limits;
    limits.min_parallel_items = 1;
    limits.grain = 1;
    limits.max_chunks = 4;
    limits.assignment = jobs::range_execution::single_task;
    frame_executor phases{pool.dispatcher(), limits};
    std::array<int, 8> input{};
    phases.begin_frame(1);
    EXPECT_EQ(phases
                  .run_phase<int>("fail", std::span<const int>{input},
                                  [](const phase_range<int, int>& range)
                                  {
                                      EXPECT_EQ(range.first, 0U);
                                      return jobs::job_result::failure(
                                          jobs::job_failure{jobs::job_errc::callback_failed});
                                  })
                  .status()
                  .code,
              frame_errc::callback_failed);
    EXPECT_TRUE(phases.statistics().failed);
    EXPECT_EQ(phases.statistics().admitted_jobs, 1U);
    phases.begin_frame(2);
    EXPECT_EQ(phases
                  .run_phase<int>("retry", std::span<const int>{input},
                                  [](const phase_range<int, int>&)
                                  {
                                  })
                  .status()
                  .code,
              frame_errc::none);
    phases.end_frame();
}

/// @brief A callback-requested cancellation suppresses subsequent planned ranges.
TEST(consumer_range_policy, single_task_cancellation_keeps_private_output_unpublished)
{
    jobs::job_system pool{1};
    frame_limits limits;
    limits.min_parallel_items = 1;
    limits.grain = 1;
    limits.max_chunks = 4;
    limits.assignment = jobs::range_execution::single_task;
    frame_executor phases{pool.dispatcher(), limits};
    std::stop_source stop;

    /// @brief Explicit borrowed cancellation source, retained through the synchronous join.
    struct input_value
    {
        std::stop_source* source; ///< Retained until every admitted callback has joined.
    };

    std::array<input_value, 8> input;
    input.fill({&stop});
    phases.begin_frame(1, {.cancellation = stop.get_token()});
    EXPECT_EQ(phases
                  .run_phase<int>("cancel", std::span<const input_value>{input},
                                  [](const phase_range<input_value, int>& range)
                                  {
                                      EXPECT_EQ(range.first, 0U);
                                      range.inputs.front().source->request_stop();
                                  })
                  .status()
                  .code,
              frame_errc::cancelled);
    EXPECT_TRUE(phases.statistics().failed);
    pool.wait_idle();
    EXPECT_EQ(pool.statistics().submitted, pool.statistics().completed);
}
} // namespace atlas::ui::tests
