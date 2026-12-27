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

#include <cstdio>
#include <iostream>
#include <string_view>

/// @brief Forward process arguments into this executable's composition root and return its exit
/// status.
int main(int argc, char** argv)
{
    using namespace atlas::jobs::workloads;
    const auto mode = argc == 2 ? std::string_view{argv[1]} : std::string_view{};
    if (mode == "--task-storage-study" || mode == "--task-storage-study-smoke")
    {
        return write_task_storage_study(std::cout, mode == "--task-storage-study-smoke") ? 0 : 1;
    }

    if (mode == "--range-study" || mode == "--range-study-smoke")
    {
        return write_range_study(std::cout, mode == "--range-study-smoke") ? 0 : 1;
    }

    const bool admission_smoke = mode == "--admission-study-smoke";
    if (admission_smoke || mode == "--admission-study")
    {
        return write_admission_study(std::cout, admission_smoke) ? 0 : 1;
    }

    if (mode == "--allocation-study")
    {
        return write_allocation_study(std::cout) ? 0 : 1;
    }

    if (mode == "--help")
    {
        return std::fputs(
                   "atlas_jobs_benchmark [--task-storage-study] [--task-storage-study-smoke] "
                   "[--range-study] [--range-study-smoke] "
                   "[--allocation-study] [--admission-study] "
                   "[--admission-study-smoke] [--smoke] "
                   "[--size N] [--grain "
                   "N] [--rounds N] "
                   "[--workers N] [--seed N] [--repetitions N] [--machine LABEL]\n",
                   stdout) < 0
                   ? 1
                   : 0;
    }

    const auto options = parse_options(argc, argv);
    if (!options)
    {
        std::fputs("Invalid job benchmark arguments. Use --help for options.\n", stderr);
        return 1;
    }

    const auto result = measure(*options);
    if (!result)
    {
        std::fputs("Job benchmark validation failed.\n", stderr);
        return 1;
    }

    write_report(std::cout, *options, *result);
    return std::cout ? 0 : 1;
}
