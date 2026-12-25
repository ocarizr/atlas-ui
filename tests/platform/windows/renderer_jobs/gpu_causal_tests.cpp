/** @file @brief Known CPU/jobs/queue/pass chain on one calibrated capture timeline. */
#include "resource_test_support.hpp"
#include <atlas/diagnostics/profiling.hpp>
#include <atlas/jobs/job_system.hpp>
#include <atlas/jobs_diagnostics/observer.hpp>
#include <atlas/renderer/passes.hpp>
#include <atlas/renderer_jobs/executor.hpp>
#include <sstream>

namespace atlas::renderer_jobs::tests
{
namespace
{
/// @brief Extract one serializer-owned complete event, including its correlation arguments.
std::string event(const std::string& trace, std::string_view name)
{
    const auto begin = trace.find("\"name\":\"" + std::string{name} + '"');
    EXPECT_NE(begin, std::string::npos) << name;
    if (begin == std::string::npos)
    {
        return {};
    }

    return trace.substr(begin, trace.find("}}", begin) + 2 - begin);
}

/// @brief Read a known numeric serializer field without rounding timestamps to whole microseconds.
double number(const std::string& entry, std::string_view key)
{
    const auto field = '"' + std::string{key} + "\":";
    const auto offset = entry.find(field);
    EXPECT_NE(offset, std::string::npos) << key;
    return offset == std::string::npos ? -1 : std::stod(entry.substr(offset + field.size()));
}
} // namespace

/// @brief Joined jobs finish before submission; GPU passes stay ordered inside the frame interval.
TEST(gpu_causal_trace, correlates_joined_jobs_submission_and_ordered_passes)
{
    auto capture = std::make_shared<diagnostics::profiler>();
    jobs::job_system_options options;
    options.worker_count = 2;
    options.observer = jobs_diagnostics::make_observer({}, capture);
    jobs::job_system pool{options};
    executor adapter{pool.dispatcher()};
    renderer::device graphics{{renderer::adapter_preference::software}, {}, {{}, capture}};
    renderer::resource_store resources{graphics};
    renderer::pass_renderer passes{resources};
    renderer::pass_description description;
    description.color.target =
        resources.create_texture({8, 8, renderer::texture_role::color_target});
    const std::array<renderer::vertex, 3> vertices{{{{-1, -1, 0}, {1, 1, 1, 1}, {}},
                                                    {{-1, 3, 0}, {1, 1, 1, 1}, {}},
                                                    {{3, -1, 0}, {1, 1, 1, 1}, {}}}};
    const auto geometry = resources.create_buffer({sizeof(vertices)});
    resources.upload(geometry, std::as_bytes(std::span{vertices}));
    renderer::draw_packet draw;
    draw.pipeline = passes.create_pipeline({});
    draw.vertices = geometry;
    draw.vertex_count = 3;
    description.draws.push_back(draw);
    const std::array plan{description, description, description, description};
    const auto done = passes.submit(renderer::frame_plan{plan}, adapter, {1, 4, true});
    resources.wait(done);
    passes.collect();
    pool.shutdown();
    EXPECT_EQ(passes.last_recording().worker_batches, 4U);
    EXPECT_EQ(graphics.debug_error_count(), 0U);
    EXPECT_EQ(capture->statistics().errors, 0U);
    std::ostringstream output;
    EXPECT_TRUE(capture->write_chrome_trace(output));
    const auto trace = output.str();
    if (!diagnostics::instrumentation_enabled)
    {
        EXPECT_EQ(capture->statistics().recorded, 0U);
        return;
    }

    ASSERT_EQ(passes.gpu_timing().calibration_failures, 0U);
    ASSERT_EQ(passes.gpu_timing().completed_passes, 4U);
    const auto batch = event(trace, "renderer.record.batch");
    const auto job = event(trace, "renderer recording");
    const auto submit = event(trace, "renderer.queue.submit");
    const auto frame = event(trace, "renderer.gpu.frame");
    const auto first = event(trace, "renderer.gpu.pass.0");
    const auto last = event(trace, "renderer.gpu.pass.3");
    EXPECT_EQ(number(batch, "id"), number(submit, "id"));
    EXPECT_EQ(number(frame, "id"), number(submit, "id"));
    EXPECT_EQ(number(first, "parent_id"), number(frame, "id"));
    EXPECT_EQ(number(last, "parent_id"), number(frame, "id"));
    EXPECT_NE(number(frame, "tid"), number(submit, "tid"));
    EXPECT_GT(number(frame, "device_track"), 0);
    EXPECT_NE(trace.find("\"ph\":\"s\""), std::string::npos);
    EXPECT_NE(trace.find("\"ph\":\"f\""), std::string::npos);
    EXPECT_NE(trace.find("\"origin\":\"renderer.frame\""), std::string::npos);
    bool enclosing_child = false;
    for (unsigned index = 0; index < 4; ++index)
    {
        const auto child = event(trace, "renderer recording [" + std::to_string(index) + ']');
        EXPECT_EQ(number(child, "parent_id"), number(job, "id"));
        EXPECT_LE(number(child, "ts") + number(child, "dur"), number(submit, "ts"));
        enclosing_child = enclosing_child || (number(child, "tid") == number(batch, "tid") &&
                                              number(child, "ts") <= number(batch, "ts") &&
                                              number(child, "ts") + number(child, "dur") + 0.001 >=
                                                  number(batch, "ts") + number(batch, "dur"));
    }

    EXPECT_TRUE(enclosing_child);
    EXPECT_LE(number(job, "ts") + number(job, "dur"), number(submit, "ts"));
    EXPECT_LE(number(submit, "ts"), number(frame, "ts") + 2000);
    EXPECT_LE(number(frame, "ts"), number(first, "ts"));
    EXPECT_LE(number(first, "ts") + number(first, "dur"), number(last, "ts"));
    EXPECT_LE(number(last, "ts") + number(last, "dur"), number(frame, "ts") + number(frame, "dur"));
}
} // namespace atlas::renderer_jobs::tests
