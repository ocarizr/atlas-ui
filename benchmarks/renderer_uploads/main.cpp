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
    return values[static_cast<std::size_t>(fraction * static_cast<double>(values.size() - 1))];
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
                return store.try_readback(handle);
            },
            request.destination);
        if (!actual.has_value() || *actual.value_if() != expected)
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

/// @brief Reserve the same mix of textures and buffers outside timed submissions.
bool prepare(atlas::renderer::resource_store& store, std::span<const std::byte> bytes,
             std::vector<atlas::renderer::resource_upload>& requests)
{
    using namespace atlas::renderer;
    for (std::size_t index = 0; index < assets; ++index)
    {
        if (index % 2 == 0)
        {
            const auto created = store.try_create_buffer({bytes.size()});
            if (!created.has_value())
            {
                return false;
            }

            requests.push_back({*created.value_if(), bytes});
        }
        else
        {
            const auto created = store.try_create_texture({8, 8});
            if (!created.has_value())
            {
                return false;
            }

            requests.push_back({*created.value_if(), bytes});
        }
    }

    return true;
}

/// @brief Submit one rotated strategy and retain the fence covering the complete group.
bool submit_groups(atlas::renderer::resource_store& store,
                   std::span<const atlas::renderer::resource_upload> requests,
                   std::span<const std::byte> bytes, std::size_t size,
                   atlas::renderer::completion_token& last)
{

    for (std::size_t offset = 0; offset < assets; offset += size)
    {
        const auto group = std::span{requests}.subspan(offset, size);
        const auto uploaded = size == 1 ? std::visit(
                                              [&](auto handle)
                                              {
                                                  return store.try_upload(handle, bytes);
                                              },
                                              group.front().destination)
                                        : store.try_upload(group);
        if (!uploaded.has_value())
        {
            return false;
        }

        last = *uploaded.value_if();
    }

    return true;
}

/// @brief Rotate strategies after warmup and gate all reports on exact bytes and clean validation.
int measure(bool smoke, atlas::renderer::device& graphics, atlas::renderer::resource_store& store)
{
    using namespace atlas::renderer;
    const std::vector<std::byte> bytes(256, std::byte{0x57});
    std::vector<resource_upload> requests;
    if (!prepare(store, bytes, requests))
    {
        return reject("upload study resource allocation failed");
    }

    constexpr std::array<std::size_t, 3> sizes{1, 8, 64};
    std::array<std::vector<double>, 3> submit, completion;
    const std::size_t samples = smoke ? 3 : 31;
    for (std::size_t sample = 0; sample < samples + 4; ++sample)
    {
        for (std::size_t rotation = 0; rotation < sizes.size(); ++rotation)
        {
            const auto mode = (sample + rotation) % sizes.size();
            const auto before = store.try_statistics();
            if (!before.has_value())
            {
                return reject("initial upload statistics unavailable");
            }

            const auto start = clock_type::now();
            completion_token last;
            if (!submit_groups(store, requests, bytes, sizes[mode], last))
            {
                return reject("upload submission failed");
            }

            const auto submitted = clock_type::now();
            if (!store.try_wait(last).has_value())
            {
                return reject("upload completion wait failed");
            }

            const auto finished = clock_type::now();
            const auto after = store.try_statistics();
            if (!after.has_value() ||
                after.value_if()->upload_submissions - before.value_if()->upload_submissions !=
                    assets / sizes[mode] ||
                after.value_if()->staging_allocations != 1)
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

    if (!graphics.try_wait_idle().has_value())
    {
        return reject("device did not drain");
    }

    const auto errors = graphics.try_debug_error_count();
    if (!errors.has_value() || *errors.value_if() != 0)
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

    using namespace atlas::renderer;
    const auto created = device::try_create({adapter_preference::software});
    if (!created.has_value())
    {
        return reject("software adapter is unavailable");
    }

    auto& graphics = **created.value_if();
    const auto info = graphics.try_info();
    if (!info.has_value())
    {
        return reject("adapter query failed");
    }

    std::cerr << "adapter=" << info.value_if()->adapter_name
              << ",validation=" << info.value_if()->debug_layer_active << '\n';
    const auto store =
        resource_store::try_create(graphics, {64, 1, 64, 8ULL * 1024 * 1024, 1024ULL * 1024});
    if (!store.has_value())
    {
        return reject("resource registry creation failed");
    }

    return measure(argc == 2, graphics, **store.value_if());
}
