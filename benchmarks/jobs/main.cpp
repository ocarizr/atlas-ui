/**
 * @file
 * @brief Process entry point for benchmarks/jobs; libraries remain independent of application
 * composition.
 */

#include "admission_study.hpp"
#include "allocation_study.hpp"
#include "benchmark.hpp"
#include "range_study.hpp"
#include "task_storage_study.hpp"

#include <iostream>
#include <string_view>

/// @brief Forward process arguments into this executable's composition root and return its exit
/// status.
int main(int argc, char** argv)
{
    try
    {
        const auto mode = argc == 2 ? std::string_view{argv[1]} : std::string_view{};
        if (mode == "--task-storage-study" || mode == "--task-storage-study-smoke")
        {
            atlas::jobs::workloads::write_task_storage_study(std::cout,
                                                             mode == "--task-storage-study-smoke");
            return std::cout ? 0 : 1;
        }

        if (mode == "--range-study" || mode == "--range-study-smoke")
        {
            atlas::jobs::workloads::write_range_study(std::cout, mode == "--range-study-smoke");
            return std::cout ? 0 : 1;
        }

        const bool admission_smoke = mode == "--admission-study-smoke";
        if (admission_smoke || mode == "--admission-study")
        {
            atlas::jobs::workloads::write_admission_study(std::cout, admission_smoke);
            return std::cout ? 0 : 1;
        }

        if (mode == "--allocation-study")
        {
            atlas::jobs::workloads::write_allocation_study(std::cout);
            return std::cout ? 0 : 1;
        }

        if (mode == "--help")
        {
            std::cout << "atlas_jobs_benchmark [--task-storage-study] [--task-storage-study-smoke] "
                         "[--range-study] [--range-study-smoke] "
                         "[--allocation-study] [--admission-study] "
                         "[--admission-study-smoke] [--smoke] "
                         "[--size N] [--grain "
                         "N] [--rounds N] "
                         "[--workers N] [--seed N] [--repetitions N] [--machine LABEL]\n";
            return 0;
        }

        const auto options = atlas::jobs::workloads::parse_options(argc, argv);
        const auto result = atlas::jobs::workloads::measure(options);
        atlas::jobs::workloads::write_report(std::cout, options, result);
        return std::cout ? 0 : 1;
    }
    catch (const std::exception& error)
    {
        try
        {
            std::cerr << error.what() << '\n';
        }
        catch (...)
        {
            return 3;
        }

        return 1;
    }
    catch (...)
    {
        return 2;
    }
}
