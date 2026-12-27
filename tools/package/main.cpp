/**
 * @file
 * @brief Process entry point for tools/package; libraries remain independent of application
 * composition.
 */

#include "../content/commands.hpp"

/// @brief Forward process arguments into this executable's composition root and return its exit
/// status.
int main(int argc, char** argv)
{
    return atlas::content_tools::run(
        argc, argv,
        [](const atlas::content_tools::arguments& args)
        {
            return atlas::content_tools::package(args);
        },
        false);
}
