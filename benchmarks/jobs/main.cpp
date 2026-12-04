/**
 * @file
 * @brief Process entry point for benchmarks/jobs; libraries remain independent of application
 * composition.
 */

#include "admission_study.hpp"
#include "allocation_study.hpp"
#include "benchmark.hpp"

#include <iostream>
#include <string_view>

/// @brief Forward process arguments into this executable's composition root and return its exit
/// status.
int main(int argc, char** argv)
{
    try
    {
        if (argc == 2 && std::string_view{argv[1]} == "--admission-study")
        {
            atlas::jobs::workloads::write_admission_study(std::cout);
            return std::cout ? 0 : 1;
        }

        if (argc == 2 && std::string_view{argv[1]} == "--allocation-study")
        {
            atlas::jobs::workloads::write_allocation_study(std::cout);
            return std::cout ? 0 : 1;
        }

        if (argc == 2 && std::string_view{argv[1]} == "--help")
        {
            std::cout << "atlas_jobs_benchmark [--allocation-study] [--admission-study] [--smoke] "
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
