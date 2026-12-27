/**
 * @file
 * @brief Behavioral coverage for profiling with isolated scenario ownership and cleanup.
 */

#include <atlas/diagnostics/profiling.hpp>
#include <gtest/gtest.h>

#include <sstream>
#include <thread>
#include <vector>

namespace atlas::diagnostics::tests
{
/// @brief Calibrated flow endpoints keep a namespaced identity and separate destination track.
TEST(profiling_tests, exports_cross_track_flow_and_accounts_for_missing_endpoints)
{
    profiler capture{{true, 2}};
    const auto now = profiler::clock::now();
    event_context context;
    context.id = 42;
    context.origin = "renderer.frame";
    EXPECT_TRUE(capture.flow("submit", "renderer", now, flow_phase::begin, context));
    context.device_track = 7;
    EXPECT_TRUE(capture.flow("submit", "renderer", now, flow_phase::end, context));
    EXPECT_FALSE(capture.flow("lost", "renderer", now, flow_phase::begin, context));
    EXPECT_EQ(capture.statistics().dropped, 1U);
    std::ostringstream output;
    ASSERT_TRUE(capture.write_chrome_trace(output));
    EXPECT_NE(output.str().find("\"ph\":\"s\""), std::string::npos);
    EXPECT_NE(output.str().find("\"ph\":\"f\""), std::string::npos);
    EXPECT_NE(output.str().find("\"id\":1"), std::string::npos);
    EXPECT_NE(output.str().find("\"origin\":\"renderer.frame\""), std::string::npos);
    EXPECT_NE(output.str().find("\"bp\":\"e\""), std::string::npos);
}

/// @brief Missing provenance and invalid clock intervals cannot create unidentifiable flows.
TEST(profiling_tests, rejects_flow_without_provenance_or_valid_time)
{
    profiler capture;
    const auto now = profiler::clock::now();
    event_context context;
    EXPECT_FALSE(capture.flow("flow", "test", now, flow_phase::begin, context));
    context.id = 1;
    EXPECT_FALSE(capture.flow("flow", "test", now, flow_phase::begin, context));
    context.origin = "test";
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) -- Deliberate malformed phase.
    EXPECT_FALSE(capture.flow("flow", "test", now, static_cast<flow_phase>(255), context));
    EXPECT_FALSE(
        capture.flow("flow", "test", profiler::clock::time_point{}, flow_phase::end, context));
    EXPECT_EQ(capture.statistics().recorded, 0U);
    EXPECT_EQ(capture.statistics().errors, 4U);
}

/// @brief Deferred endpoints bind to same-time slices and independent producer IDs never alias.
TEST(profiling_tests, orders_deferred_flows_and_namespaces_numeric_ids)
{
    profiler capture;
    const auto now = profiler::clock::now();
    event_context context;
    context.id = 1;
    context.origin = "first";
    EXPECT_TRUE(capture.flow("flow", "test", now, flow_phase::end, context));
    EXPECT_TRUE(capture.duration("slice", "test", now, now));
    EXPECT_TRUE(capture.flow("flow", "test", now, flow_phase::begin, context));
    context.origin = "second";
    EXPECT_TRUE(capture.flow("flow", "test", now, flow_phase::begin, context));
    std::ostringstream output;
    ASSERT_TRUE(capture.write_chrome_trace(output));
    const auto trace = output.str();
    EXPECT_LT(trace.find("\"ph\":\"X\""), trace.find("\"ph\":\"s\""));
    EXPECT_LT(trace.find("\"ph\":\"s\""), trace.find("\"ph\":\"f\""));
    EXPECT_NE(trace.find("\"id\":2"), std::string::npos);
}

/// @brief Device intervals retain their clock alignment and never occupy a CPU thread track.
TEST(profiling_tests, device_tracks_preserve_correlation_and_capture_limits)
{
    profiler capture{{true, 2}};
    const auto now = profiler::clock::now();
    event_context context;
    context.id = 42;
    context.device_track = 7;
    EXPECT_TRUE(capture.duration("gpu", "renderer.gpu", now, now, context));
    EXPECT_TRUE(capture.duration("cpu", "renderer.cpu", now, now));
    EXPECT_FALSE(capture.duration("lost", "renderer.gpu", now, now, context));
    EXPECT_EQ(capture.statistics().dropped, 1U);
    std::ostringstream output;
    ASSERT_TRUE(capture.write_chrome_trace(output));
    EXPECT_NE(output.str().find("\"device_track\":7"), std::string::npos);
    EXPECT_NE(output.str().find("\"tid\":1"), std::string::npos);
    EXPECT_NE(output.str().find("\"tid\":2"), std::string::npos);
    EXPECT_NE(output.str().find("\"id\":42"), std::string::npos);
    capture.clear();
    EXPECT_TRUE(capture.duration("after", "test", now, now));
    std::ostringstream cleared;
    ASSERT_TRUE(capture.write_chrome_trace(cleared));
    EXPECT_EQ(cleared.str().find("Device queue"), std::string::npos);
    EXPECT_NE(cleared.str().find("\"tid\":1"), std::string::npos);
}

/// @brief Verify durations and scopes export chrome events with escaped text.
TEST(profiling_tests, durations_and_scopes_export_chrome_events_with_escaped_text)
{
    profiler capture;
    const auto start = profiler::clock::now();
    EXPECT_TRUE(
        capture.duration("quote\"\n", "jobs", start, start + std::chrono::nanoseconds{1500}));
    {
        profile_scope scope{capture, "scope", "test"};
    }
    EXPECT_EQ(capture.statistics().recorded, 2U);
    std::ostringstream output;
    ASSERT_TRUE(capture.write_chrome_trace(output));
    EXPECT_NE(output.str().find("\"traceEvents\":["), std::string::npos);
    EXPECT_NE(output.str().find("quote\\\"\\n"), std::string::npos);
    EXPECT_NE(output.str().find("\"dur\":1.500"), std::string::npos);
    EXPECT_NE(output.str().find("\"ph\":\"X\""), std::string::npos);
}

/// @brief Verify capacity and invalid intervals are observable.
TEST(profiling_tests, capacity_and_invalid_intervals_are_observable)
{
    profiling_options options;
    options.max_events = 1;
    profiler capture{options};
    const auto now = profiler::clock::now();
    EXPECT_FALSE(capture.duration("invalid", "test", now, now - std::chrono::nanoseconds{1}));
    EXPECT_TRUE(capture.duration("first", "test", now, now));
    EXPECT_FALSE(capture.duration("second", "test", now, now));
    EXPECT_EQ(capture.statistics().dropped, 1U);
    EXPECT_EQ(capture.statistics().errors, 1U);
    capture.clear();
    EXPECT_EQ(capture.statistics().recorded, 0U);
}

/// @brief Verify concurrent producers use distinct tracks and bounded storage.
TEST(profiling_tests, concurrent_producers_use_distinct_tracks_and_bounded_storage)
{
    profiler capture;
    std::vector<std::jthread> producers;
    producers.reserve(4);
    for (int index = 0; index < 4; ++index)
    {
        producers.emplace_back(
            [&]
            {
                for (int event = 0; event < 32; ++event)
                {
                    profile_scope scope{capture, "work", "test"};
                }
            });
    }

    producers.clear();
    EXPECT_EQ(capture.statistics().recorded, 128U);
    EXPECT_EQ(capture.statistics().dropped, 0U);
}
} // namespace atlas::diagnostics::tests
