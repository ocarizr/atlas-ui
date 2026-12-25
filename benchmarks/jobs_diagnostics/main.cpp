/** @file @brief Manual overhead evidence and CI correctness/schema smoke entry point. */
#include "overhead_study.hpp"
#include <cstdio>
#include <iostream>

#include <string_view>

/// @brief Keep performance measurements separate from optional correctness smoke samples.
int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && std::string_view{argv[1]} == "--smoke";
    const bool scope = argc == 2 && std::string_view{argv[1]} == "--scopes";
    const bool trace = argc == 2 && std::string_view{argv[1]} == "--trace";
    const bool workload_trace = argc == 2 && std::string_view{argv[1]} == "--workload-trace";
    const bool allocation = argc == 2 && std::string_view{argv[1]} == "--allocation-paths";
    const bool scope_smoke = argc == 2 && std::string_view{argv[1]} == "--scopes-smoke";
    if (argc > 2 ||
        (argc == 2 && !smoke && !scope && !trace && !workload_trace && !allocation && !scope_smoke))
    {
        std::fputs("use --smoke, --scopes, --scopes-smoke, "
                   "--allocation-paths, --trace, --workload-trace or no arguments"
                   "\n",
                   stderr);
        return 1;
    }

    if (workload_trace)
    {
#ifdef ATLAS_OVERHEAD_BASELINE
        std::fputs("Workload trace is unavailable in the legacy baseline"
                   "\n",
                   stderr);
        return 1;
#else
        return atlas::jobs_diagnostics::benchmarks::workload_trace(std::cout) ? 0 : 1;
#endif
    }
    else if (trace)
    {
#ifdef ATLAS_OVERHEAD_BASELINE
        std::fputs("Causal export is unavailable in the baseline"
                   "\n",
                   stderr);
        return 1;
#else
        return atlas::jobs_diagnostics::benchmarks::causal_study(std::cout) ? 0 : 1;
#endif
    }
    else if (allocation)
    {
        return atlas::jobs_diagnostics::benchmarks::allocation_paths(std::cout) ? 0 : 1;
    }
    else if (scope || scope_smoke)
    {
        return atlas::jobs_diagnostics::benchmarks::scope_study(std::cout, scope_smoke) ? 0 : 1;
    }
    else
    {
        if (!atlas::jobs_diagnostics::benchmarks::overhead_study(std::cout, smoke))
        {
            std::fputs("Job overhead study failed to complete a validated sample\n", stderr);
            return 1;
        }
    }

    return 0;
}
