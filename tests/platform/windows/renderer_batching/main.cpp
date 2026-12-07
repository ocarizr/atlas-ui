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

/// @brief All measured series contain an odd number of samples.
double median(std::vector<double> values)
{
    std::ranges::sort(values);
    return values.at(values.size() / 2);
}
} // namespace

/// @brief Gate reporting on exact images, rejected cancellation, call counts and native errors.
void study::run(scenario shape, UINT count, bool smoke)
{
    const UINT samples = smoke ? 3U : 21U;
    const auto regular = make_pipeline(*device_, shape, false);
    const auto instances = make_pipeline(*device_, shape, true);
    std::array<prepared_geometry, 4> prepared;
    std::array<std::vector<double>, 4> preparation, cpu, gpu;

    for (std::size_t index = 0; index < modes.size(); ++index)
    {
        for (UINT sample = 0; sample < samples + 4; ++sample)
        {
            const auto start = clock_type::now();
            const auto data = prepare(modes[index], count);
            const auto elapsed =
                std::chrono::duration<double, std::micro>(clock_type::now() - start).count();
            if (sample >= 4)
            {
                preparation[index].push_back(elapsed);
            }
        }

        const auto data = prepare(modes[index], count);
        prepared[index].mode = modes[index];
        prepared[index].pipeline = modes[index] == strategy::instanced ? instances : regular;
        prepared[index].bytes =
            data.vertices.size() * sizeof(vertex) + data.indices.size() * sizeof(UINT);
        prepared[index].vertices = upload(std::as_bytes(std::span{data.vertices}));
        if (!data.indices.empty())
        {
            prepared[index].indices = upload(std::as_bytes(std::span{data.indices}));
        }
    }

    std::vector<std::byte> reference;
    for (const auto& input : prepared)
    {
        verify(input, shape, count, reference);
    }

    for (UINT sample = 0; sample < samples + 4; ++sample)
    {
        for (std::size_t offset = 0; offset < modes.size(); ++offset)
        {
            const auto index = (sample + offset) % modes.size();
            const auto result = submit(prepared[index], shape, count);
            const auto expected = index == 0 ? count : (count + shape.run - 1) / shape.run;
            if (result.draws != expected)
            {
                throw std::runtime_error(
                    "native batching draw count differs from expected adjacent runs");
            }

            if (sample >= 4)
            {
                cpu[index].push_back(result.cpu);
                gpu[index].push_back(result.gpu);
            }
        }
    }

    if (device_->errors() != 0)
    {
        throw std::runtime_error("native debug validation rejected batching study");
    }

    for (std::size_t index = 0; index < modes.size(); ++index)
    {
        std::cout << shape.name << ',' << count << ',' << names[index] << ','
                  << (index == 0 ? count : (count + shape.run - 1) / shape.run) << ','
                  << prepared[index].bytes << ',' << median(preparation[index]) << ','
                  << median(cpu[index]) << ',' << median(gpu[index]) << ",exact,0\n";
    }

    resources_->collect(resources_->completed());
}
} // namespace atlas::renderer::benchmarks

/// @brief Select an explicit software/debug smoke run or a full adapter measurement.
int main(int argc, char** argv)
{
    try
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

        study host{warp, debug};
        std::cout << "adapter=" << host.info().adapter_name << " software=" << host.info().software
                  << " debug=" << host.info().debug_layer_active << " samples=" << (smoke ? 3 : 21)
                  << '\n';
        std::cout << "scenario,quads,strategy,draws,geometry_bytes,prepare_cpu_us,submit_cpu_us,"
                     "draw_gpu_us,pixels,debug_errors\n";
        constexpr std::array shapes{scenario{"alpha", 4096, false, false},
                                    scenario{"texture-clip-runs", 16, true, false},
                                    scenario{"texture-clip-breaks", 1, true, false},
                                    scenario{"depth-alpha", 16, false, true}};
        for (const auto shape : shapes)
        {
            for (const UINT count : {64U, 1024U, 4096U})
            {
                if (!smoke || count == 64)
                {
                    host.run(shape, count, smoke);
                }
            }
        }
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    catch (...)
    {
        std::fputs("unknown batching study failure\n", stderr);
        return 1;
    }

    return 0;
}
