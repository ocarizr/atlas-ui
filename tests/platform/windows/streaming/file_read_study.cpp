/** @file @brief Compare exact and grouped reads on the production Windows IOCP backend. */
#include "../../../streaming/temporary_directory.hpp"
#include "profiled_iocp.hpp"
#include "streamer_state.hpp"
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <string_view>

namespace atlas::streaming::tests
{
namespace
{
constexpr std::size_t page_bytes = 4096;      ///< Byte count per logical read.
constexpr std::size_t requests_per_batch = 4; ///< Logical reads ready together.
constexpr std::size_t pages_per_window = 16;  ///< Pages reserved for each batch's offsets.
constexpr std::size_t window_count = 32;      ///< Disjoint windows reused across samples.
/// @brief Total size of the repeatable on-disk fixture.
constexpr std::size_t fixture_bytes = page_bytes * pages_per_window * window_count;

/// @brief Admitted work held until the completion identity is checked.
using operation = std::shared_ptr<detail::read_operation>;
/// @brief Native operations covering the logical ranges in a batch.
using batch = std::vector<operation>;

/// @brief Fill the fixture reproducibly with bytes that distinguish different offsets.
std::vector<std::uint8_t> make_fixture(const std::filesystem::path& path)
{
    auto expected = std::vector<std::uint8_t>(fixture_bytes);
    std::mt19937 random{60};
    for (auto& byte : expected)
    {
        byte = static_cast<std::uint8_t>(random());
    }

    std::ofstream file{path, std::ios::binary};
    file.write(reinterpret_cast<const char*>(expected.data()),
               static_cast<std::streamsize>(expected.size()));
    file.close();
    if (!file)
    {
        std::fputs("Cannot write the read study fixture\n", stderr);
        return {};
    }

    return expected;
}

/// @brief Preplan a batch of four logical requests or one physical span that contains them all.
batch make_batch(const std::shared_ptr<detail::buffer_memory>& memory, std::size_t first,
                 std::size_t stride, bool grouped)
{
    batch result;
    const auto count = grouped ? 1 : requests_per_batch;
    const auto size = grouped ? page_bytes + (requests_per_batch - 1) * stride : page_bytes;
    for (std::size_t index = 0; index < count; ++index)
    {
        auto work = std::make_shared<detail::read_operation>();
        work->request = {"study", first + index * stride, size};
        work->reservation = detail::reserve_buffer(memory, size, fixture_bytes);
        result.push_back(std::move(work));
    }

    return result;
}

/// @brief Time native ownership through terminal completion, then verify the exact bytes.
std::optional<study_clock::duration> run_batch(detail::file_io& backend, const asset_source& source,
                                               batch pending,
                                               std::span<const std::uint8_t> expected)
{
    std::vector<detail::file_completion> completed;
    completed.reserve(pending.size());
    const auto start = study_clock::now();
    const auto deadline = start + std::chrono::seconds{3};
    for (const auto& work : pending)
    {
        if (backend.start(work, source))
        {
            std::fputs("Expected a queued completion for a nonempty read\n", stderr);
            return {};
        }
    }

    while (completed.size() != pending.size())
    {
        if (auto result = backend.poll(true))
        {
            completed.push_back(std::move(*result));
        }
        else if (study_clock::now() >= deadline)
        {
            std::fputs("Timed out draining the read study batch\n", stderr);
            return {};
        }
    }

    const auto elapsed = study_clock::now() - start;
    for (const auto& completion : completed)
    {
        const auto found = std::ranges::find(pending, completion.operation);
        if (found == pending.end())
        {
            std::fputs("Unexpected or duplicate read study completion\n", stderr);
            return {};
        }

        const auto& request = completion.operation->request;
        found->reset();
        const auto* bytes = std::get_if<std::shared_ptr<const asset_bytes>>(&completion.result);
        if (!bytes || !*bytes ||
            !std::ranges::equal(**bytes, expected.subspan(request.offset, request.size)))
        {
            std::fputs("Read study bytes differ from the fixture range\n", stderr);
            return {};
        }
    }

    return elapsed;
}

/// @brief Report elapsed microseconds with sub-microsecond precision.
double microseconds(study_clock::duration elapsed)
{
    return std::chrono::duration<double, std::micro>{elapsed}.count();
}

/// @brief Check call counts and allocator cleanup independently of timing.
bool run_sample(const asset_source& source, std::span<const std::uint8_t> expected,
                std::size_t stride, bool grouped, std::size_t batches, std::size_t sample)
{
    const auto api = std::make_shared<profiled_iocp>();
    const auto memory = std::make_shared<detail::buffer_memory>(nullptr);
    const auto backend = detail::make_iocp_backend(api);
    auto wall = study_clock::duration::zero();
    for (std::size_t index = 0; index < batches; ++index)
    {
        const auto first_page = ((index * 13) % window_count) * pages_per_window;
        auto work = make_batch(memory, first_page * page_bytes, stride, grouped);
        const auto elapsed = run_batch(*backend, source, std::move(work), expected);
        if (!elapsed)
        {
            return false;
        }

        wall += *elapsed;
    }

    const auto physical_reads = grouped ? batches : batches * requests_per_batch;
    const auto bytes_per_batch =
        grouped ? page_bytes + (requests_per_batch - 1) * stride : page_bytes * requests_per_batch;
    if (api->open.calls != physical_reads || api->size.calls != physical_reads ||
        api->association.calls != physical_reads || api->submit.calls != physical_reads ||
        api->release.calls != physical_reads || api->submitted_bytes != batches * bytes_per_batch ||
        memory->resident.load() != 0)
    {
        std::fputs("Read study native call counts or buffer cleanup differed\n", stderr);
        return {};
    }

    std::cout << (std::holds_alternative<file_snapshot>(source) ? "versioned" : "loose") << ','
              << stride << ',' << (grouped ? "grouped" : "individual") << ',' << sample << ','
              << batches * requests_per_batch << ',' << api->submitted_bytes << ','
              << api->submit.calls << ',' << api->dequeue.calls << ',' << microseconds(wall) << ','
              << microseconds(api->open.elapsed) << ',' << microseconds(api->size.elapsed) << ','
              << microseconds(api->association.elapsed) << ',' << microseconds(api->submit.elapsed)
              << ',' << microseconds(api->dequeue.elapsed) << ','
              << microseconds(api->release.elapsed) << '\n';
    return std::cout.good();
}

/// @brief Pair the same warm workloads and alternate which policy runs first.
bool run_study(bool smoke)
{
    const temporary_directory assets;
    const auto path = assets.path();
    if (path.empty())
    {
        return false;
    }

    const auto expected = make_fixture(path);
    if (expected.size() != fixture_bytes)
    {
        return false;
    }

    std::cout
        << "source,stride_bytes,policy,sample,logical_reads,physical_bytes,physical_reads,"
           "dequeue_calls,wall_us,open_us,size_us,associate_us,submit_us,dequeue_us,close_us\n";
    for (const asset_source& source :
         {asset_source{loose_file_asset{path}}, asset_source{file_snapshot{path}}})
    {
        for (const auto stride : {page_bytes, 4 * page_bytes})
        {
            for (std::size_t sample = 0; sample < (smoke ? 1U : 8U); ++sample)
            {
                const bool grouped_first = sample % 2 != 0;
                const auto batches = smoke ? 2U : (sample == 0 ? 32U : 256U);
                if (!run_sample(source, expected, stride, grouped_first, batches, sample) ||
                    !run_sample(source, expected, stride, !grouped_first, batches, sample))
                {
                    return false;
                }
            }
        }
    }

    return std::cout.good();
}
} // namespace
} // namespace atlas::streaming::tests

/// @brief Run the complete measurement or a short correctness check for CTest.
int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && std::string_view{argv[1]} == "--smoke";
    if (argc != 1 && !smoke)
    {
        std::fputs("Usage: atlas_streaming_file_read_study [--smoke]\n", stderr);
        return 1;
    }

    return atlas::streaming::tests::run_study(smoke) ? 0 : 1;
}
