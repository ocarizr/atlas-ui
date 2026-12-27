/** @file @brief Reproducible geometry study with full-image gates and interleaved samples. */
#include "study.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>

namespace atlas::renderer::benchmarks
{
namespace
{
using clock_type = std::chrono::steady_clock; ///< Monotonic CPU sampling.
/// @brief Fixed strategy identities; sampling rotates their execution order.
constexpr std::array modes{strategy::packets, strategy::adjacent, strategy::indexed,
                           strategy::instanced};
constexpr std::array names{"packets", "adjacent", "indexed", "instanced"}; ///< CSV strategy names.

/// @brief Keep rejection diagnostics distinct from CSV measurements.
const char* message(study_errc error) noexcept
{
    switch (error)
    {
        case study_errc::invalid_geometry:
            return "batching study requires 1..4096 quads";
        case study_errc::cancelled:
            return "cancelled before recording";
        case study_errc::native_failure:
            return "graphics operation failed";
        case study_errc::timestamp:
            return "invalid study GPU timestamps";
        case study_errc::no_paint:
            return "reference did not paint the first quad";
        case study_errc::mismatch:
            return "batching pixel mismatch";
        case study_errc::side_effect:
            return "cancelled study published GPU work or changed pixels";
        case study_errc::draw_count:
            return "draw count differs from expected adjacent runs";
        case study_errc::validation:
            return "native debug validation rejected batching study";
    }

    return "invalid study result";
}

/// @brief All measured series contain an odd number of samples.
double median(std::vector<double> values)
{
    std::ranges::sort(values);
    return values[values.size() / 2];
}

/// @brief Sample geometry generation separately from upload and native execution.
bool sample_preparation(strategy mode, UINT count, std::vector<double>& timings, UINT samples)
{
    for (UINT sample = 0; sample < samples + 4; ++sample)
    {
        const auto start = clock_type::now();
        const auto data = prepare(mode, count);
        const auto elapsed =
            std::chrono::duration<double, std::micro>(clock_type::now() - start).count();
        if (!data.has_value())
        {
            return false;
        }

        if (sample >= 4)
        {
            timings.push_back(elapsed);
        }
    }

    return true;
}
} // namespace

/// @brief Gate reporting on exact images, rejected cancellation, call counts and native errors.
study_result<> study::run(scenario shape, UINT count, bool smoke)
{
    const UINT samples = smoke ? 3U : 21U;
    const auto regular = make_pipeline(*device_, shape, false);
    const auto instances = make_pipeline(*device_, shape, true);
    if (!regular || !instances)
    {
        return study_result<>::failure(study_errc::native_failure);
    }

    std::array<prepared_geometry, 4> prepared;
    std::array<std::vector<double>, 4> preparation, cpu, gpu;

    for (std::size_t index = 0; index < modes.size(); ++index)
    {
        if (!sample_preparation(modes[index], count, preparation[index], samples))
        {
            return study_result<>::failure(study_errc::invalid_geometry);
        }

        const auto built = prepare(modes[index], count);
        if (!built.has_value())
        {
            return study_result<>::failure(*built.error_if());
        }

        const auto& data = *built.value_if();
        prepared[index].mode = modes[index];
        prepared[index].pipeline = modes[index] == strategy::instanced ? instances : regular;
        prepared[index].bytes =
            data.vertices.size() * sizeof(vertex) + data.indices.size() * sizeof(UINT);
        prepared[index].vertices = upload(std::as_bytes(std::span{data.vertices}));
        if (!data.indices.empty())
        {
            prepared[index].indices = upload(std::as_bytes(std::span{data.indices}));
        }

        if (!prepared[index].vertices || (!data.indices.empty() && !prepared[index].indices))
        {
            return study_result<>::failure(study_errc::native_failure);
        }
    }

    std::vector<std::byte> reference;
    for (const auto& input : prepared)
    {
        auto verified = verify(input, shape, count, reference);
        if (!verified.has_value())
        {
            return verified;
        }
    }

    for (UINT sample = 0; sample < samples + 4; ++sample)
    {
        for (std::size_t offset = 0; offset < modes.size(); ++offset)
        {
            const auto index = (sample + offset) % modes.size();
            const auto sample_result = submit(prepared[index], shape, count);
            if (!sample_result.has_value())
            {
                return study_result<>::failure(*sample_result.error_if());
            }

            const auto& result = *sample_result.value_if();
            const auto expected = index == 0 ? count : (count + shape.run - 1) / shape.run;
            if (result.draws != expected)
            {
                return study_result<>::failure(study_errc::draw_count);
            }

            if (sample >= 4)
            {
                cpu[index].push_back(result.cpu);
                gpu[index].push_back(result.gpu);
            }
        }
    }

    const auto errors = device_->errors();
    if (!errors.has_value() || *errors.value_if() != 0 || !resources_->refresh().has_value())
    {
        return study_result<>::failure(study_errc::validation);
    }

    for (std::size_t index = 0; index < modes.size(); ++index)
    {
        std::cout << shape.name << ',' << count << ',' << names[index] << ','
                  << (index == 0 ? count : (count + shape.run - 1) / shape.run) << ','
                  << prepared[index].bytes << ',' << median(preparation[index]) << ','
                  << median(cpu[index]) << ',' << median(gpu[index]) << ",exact,0\n";
    }

    return study_result<>::success();
}
} // namespace atlas::renderer::benchmarks

/// @brief Select an explicit software/debug smoke run or a full adapter measurement.
int main(int argc, char** argv)
{
    using namespace atlas::renderer::benchmarks;
    bool warp = false, smoke = false, debug = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::string_view argument{argv[index]};
        if (argument == "--warp")
        {
            warp = true;
        }
        else if (argument == "--smoke")
        {
            smoke = true;
        }
        else if (argument == "--debug")
        {
            debug = true;
        }
        else
        {
            std::cerr << "usage: atlas_renderer_batching_study [--warp] [--smoke] [--debug]\n";
            return 2;
        }
    }

    study host;
    if (!host.initialize(warp, debug))
    {
        std::fputs("batching study initialization failed\n", stderr);
        return 1;
    }

    std::cout << "adapter=" << host.info().adapter_name << " software=" << host.info().software
              << " debug=" << host.info().debug_layer_active << " samples=" << (smoke ? 3 : 21)
              << '\n';
    std::cout << "scenario,quads,strategy,draws,geometry_bytes,prepare_cpu_us,submit_cpu_us,"
                 "draw_gpu_us,pixels,debug_errors\n";
    constexpr std::array shapes{
        scenario{"alpha", 4096, false, false}, scenario{"texture-clip-runs", 16, true, false},
        scenario{"texture-clip-breaks", 1, true, false}, scenario{"depth-alpha", 16, false, true}};
    for (const auto shape : shapes)
    {
        for (const UINT count : {64U, 1024U, 4096U})
        {
            if (!smoke || count == 64)
            {
                const auto observed = host.run(shape, count, smoke);
                if (const auto* error = observed.error_if())
                {
                    std::fprintf(stderr, "%s (%u quads) failed: %s\n", shape.name, count,
                                 message(*error));
                    return 1;
                }
            }
        }
    }

    return 0;
}
