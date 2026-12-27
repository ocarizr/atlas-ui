/** @file @brief Validate the paint benchmark command before constructing its worker pool. */
#include "layout_probe.hpp"
#include <iostream>
#include <string_view>

/// @brief Emit machine-readable measurements; --smoke checks references without speed claims.
int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && std::string_view{argv[1]} == "--smoke";
    if (argc > 2 || (argc == 2 && !smoke))
    {
        std::cerr << "use --smoke or no arguments" << "\n";
        return 1;
    }

    return atlas::ui::benchmarks::run_paint_benchmark(smoke);
}
