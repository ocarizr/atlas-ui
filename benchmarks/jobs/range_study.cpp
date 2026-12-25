/** @file @brief Range strategy comparisons with alternating order and separate allocation waves. */
#include "range_study.hpp"
#include "range_producers.hpp"

#include <ostream>

namespace atlas::jobs::workloads
{
namespace
{
/// @brief Compare all strategies on one persistent runtime and producer set.
bool sample_case(std::ostream& output, const range_detail::case_options& options, bool smoke)
{
    using namespace range_detail;
    const auto [size, grain, rounds, workers, count, uneven] = options;
    producers producer_set{options};
    for (int warmup = 0; warmup < 3; ++warmup)
    {
        for (const auto mode : strategies)
        {
            if (!producer_set.wave(mode))
            {
                return false;
            }
        }
    }

    output << " <case size=\"" << size << "\" grain=\"" << grain << "\" rounds=\"" << rounds
           << "\" workers=\"" << workers << "\" producers=\"" << count << "\" shape=\""
           << (uneven ? "uneven" : "regular") << "\">\n";
    const std::size_t repetitions = smoke ? 2 : 100;
    for (std::size_t sample = 0; sample < repetitions; ++sample)
    {
        // Rotate the starting strategy and alternate traversal direction.
        // Allocation censuses run after all timed samples.
        for (std::size_t position = 0; position < strategies.size(); ++position)
        {
            const auto index =
                (sample + (sample % 2 != 0 ? strategies.size() - 1 - position : position)) %
                strategies.size();
            const auto result = producer_set.wave(strategies[index]);
            if (!result)
            {
                return false;
            }

            output << "  <sample strategy=\"" << names[index] << "\" index=\"" << sample
                   << "\" elapsed_ns=\"" << result->elapsed << "\" submission_ns=\""
                   << result->submission << "\" verified=\"1\"/>\n";
        }
    }

    for (std::size_t index = 0; index < strategies.size(); ++index)
    {
        const auto result = producer_set.wave(strategies[index], true);
        if (!result)
        {
            return false;
        }

        const auto chunks = size / grain + (size % grain != 0);
        const auto children =
            size <= grain || strategies[index] == strategy::single_task
                ? 0
                : (strategies[index] == strategy::chunks ? chunks : std::min(chunks, workers));
        const auto expected =
            strategies[index] == strategy::sequential ? 0 : count * (1 + children);
        if (result->tasks != expected)
        {
            return false;
        }

        output << "  <census strategy=\"" << names[index] << "\" requests=\""
               << result->allocations.calls << "\" requested_bytes=\""
               << result->allocations.requested_bytes << "\" tasks=\"" << result->tasks
               << "\" remaining_records=\"" << result->remaining_records << "\"/>\n";
    }

    // Default unlimited admission does not count records. Check lifetime separately with an
    // enabled budget; never infer live/retained memory from the unlimited runtime's zero counter.
    producers bounded{options, true};
    for (std::size_t index = 0; index < strategies.size(); ++index)
    {
        const auto result = bounded.wave(strategies[index]);
        if (!result)
        {
            return false;
        }

        if (strategies[index] != strategy::sequential && !result->peak_records)
        {
            return false;
        }

        output << "  <lifecycle strategy=\"" << names[index]
               << "\" capacity=\"65536\" peak_records=\"" << result->peak_records
               << "\" remaining_records=\"" << result->remaining_records << "\"/>\n";
    }

    output << " </case>\n";
    return output.good();
}
} // namespace

/// @brief Emit the fixed experiment matrix; ordinary CI uses only the short correctness mode.
bool write_range_study(std::ostream& output, bool smoke)
{
    if (!verify_allocation_counter())
    {
        return false;
    }

    output << "<job_range_study schema_version=\"2\" compiler=\"" << ATLAS_BENCHMARK_COMPILER
           << "\" configuration=\"" << ATLAS_BENCHMARK_CONFIGURATION << "\" hardware_threads=\""
           << std::thread::hardware_concurrency() << "\" job_sanitizer=\"" << ATLAS_JOBS_SANITIZER
           << "\" seed=\"42\" warmups=\"3\">\n";
    for (const auto size : {0U, 17U})
    {
        for (const bool uneven : {false, true})
        {
            if (!sample_case(output, {size, 32, 8, 1, 1, uneven}, smoke))
            {
                return false;
            }
        }
    }

    for (const auto size : (smoke ? std::vector{257U} : std::vector{257U, 8192U}))
    {
        for (const auto grain : (smoke ? std::vector{32U} : std::vector{32U, 512U}))
        {
            for (const auto rounds : (smoke ? std::vector{8U} : std::vector{0U, 8U, 32U, 128U}))
            {
                for (const auto workers : {1U, 4U})
                {
                    for (const auto count : {1U, 4U})
                    {
                        for (const bool uneven : {false, true})
                        {
                            if (!sample_case(output, {size, grain, rounds, workers, count, uneven},
                                             smoke))
                            {
                                return false;
                            }
                        }
                    }
                }
            }
        }
    }

    output << "</job_range_study>\n";
    return output.good();
}
} // namespace atlas::jobs::workloads
