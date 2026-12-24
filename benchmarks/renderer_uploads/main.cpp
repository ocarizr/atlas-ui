/** @file @brief Small-asset submission throughput and completion latency with exact-byte gates. */
#include <algorithm>
#include <array>
#include <atlas/renderer/resources.hpp>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string_view>

namespace
{
using clock_type = std::chrono::steady_clock; ///< CPU wall clock, including explicit GPU waits.
constexpr std::size_t assets = 64; ///< Equal mix of 256-byte buffers and 8x8 RGBA textures.

/// @brief Report distribution quantiles for a nonempty measured sample set.
double quantile(std::vector<double> values, double fraction)
{
    std::ranges::sort(values);
    return values.at(static_cast<std::size_t>(fraction * static_cast<double>(values.size() - 1)));
}

/// @brief Validate each strategy independently outside its measured interval.
bool verify(atlas::renderer::resource_store& store,
            std::span<const atlas::renderer::resource_upload> requests,
            const std::vector<std::byte>& expected)
{
    for (const auto& request : requests)
    {
        const auto actual = std::visit(
            [&](auto handle)
            {
                return store.readback(handle);
            },
            request.destination);
        if (actual != expected)
        {
            return false;
        }
    }

    return true;
}

/// @brief Return the specific rejection before printing a timing report.
int reject(const char* message) noexcept
{
    std::fprintf(stderr, "%s\n", message);
    return 1;
}

/// @brief Rotate strategies after warmup; gate all reports on exact bytes and clean validation.
int run(bool smoke)
{
    using namespace atlas::renderer;
    device graphics{{adapter_preference::software}};
    const auto info = graphics.info();
    std::cerr << "adapter=" << info.adapter_name << ",validation=" << info.debug_layer_active
              << '\n';
    resource_store store{graphics, {64, 1, 64, 8ULL * 1024 * 1024, 1024ULL * 1024}};
    const std::vector<std::byte> bytes(256, std::byte{0x57});
    std::vector<resource_upload> requests;
    for (std::size_t index = 0; index < assets; ++index)
    {
        if (index % 2 == 0)
        {
            requests.push_back({store.create_buffer({bytes.size()}), bytes});
        }
        else
        {
            requests.push_back({store.create_texture({8, 8}), bytes});
        }
    }

    constexpr std::array<std::size_t, 3> sizes{1, 8, 64};
    std::array<std::vector<double>, 3> submit, completion;
    const std::size_t samples = smoke ? 3 : 31;
    for (std::size_t sample = 0; sample < samples + 4; ++sample)
    {
        for (std::size_t rotation = 0; rotation < sizes.size(); ++rotation)
        {
            const auto mode = (sample + rotation) % sizes.size();
            const auto before = store.statistics().upload_submissions;
            const auto start = clock_type::now();
            completion_token last;
            for (std::size_t offset = 0; offset < assets; offset += sizes[mode])
            {
                const auto group = std::span{requests}.subspan(offset, sizes[mode]);
                if (sizes[mode] == 1)
                {
                    last = std::visit(
                        [&](auto handle)
                        {
                            return store.upload(handle, bytes);
                        },
                        group.front().destination);
                }
                else
                {
                    last = store.upload(group);
                }
            }

            const auto submitted = clock_type::now();
            store.wait(last);
            const auto finished = clock_type::now();
            if (store.statistics().upload_submissions - before != assets / sizes[mode] ||
                store.statistics().staging_allocations != 1)
            {
                return reject("unexpected submission or staging allocation count");
            }

            if (sample >= 4)
            {
                submit[mode].push_back(
                    std::chrono::duration<double, std::micro>(submitted - start).count());
                completion[mode].push_back(
                    std::chrono::duration<double, std::micro>(finished - start).count());
            }

            if (sample == 0 && !verify(store, requests, bytes))
            {
                return reject("small-asset readback differs from the upload snapshot");
            }
        }
    }

    if (!verify(store, requests, bytes))
    {
        return reject("small-asset readback differs from the upload snapshot");
    }

    graphics.wait_idle();
    if (graphics.debug_error_count() != 0)
    {
        return reject("upload study emitted native validation errors");
    }

    std::cout
        << "batch_size,assets,submit_median_us,complete_median_us,complete_p95_us,assets_per_s\n";
    for (std::size_t mode = 0; mode < sizes.size(); ++mode)
    {
        const auto latency = quantile(completion[mode], 0.5);
        std::cout << sizes[mode] << ',' << assets << ',' << quantile(submit[mode], 0.5) << ','
                  << latency << ',' << quantile(completion[mode], 0.95) << ','
                  << static_cast<double>(assets) * 1e6 / latency << '\n';
    }

    return 0;
}
} // namespace

/// @brief Accept only an optional short smoke run; failures produce a nonzero process status.
int main(int argc, char** argv)
{
    if (argc > 2 || (argc == 2 && std::string_view{argv[1]} != "--smoke"))
    {
        return reject("usage: atlas_renderer_upload_study [--smoke]");
    }

    try
    {
        return run(argc == 2);
    }
    catch (const std::exception& error)
    {
        return reject(error.what());
    }
    catch (...)
    {
        return reject("unknown upload study failure");
    }
}
