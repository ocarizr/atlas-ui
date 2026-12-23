/**
 * @file
 * @brief Process entry point for tools/cook; libraries remain independent of application
 * composition.
 */

#include "../content/commands.hpp"

namespace atlas::content_tools
{
/// @brief Cook the saved catalog roots selected by the content tool.
void cook(const arguments& args)
{
    (void)cook_project(args, {});
}
} // namespace atlas::content_tools

/// @brief Forward process arguments into this executable's composition root and return its exit
/// status.
int main(int argc, char** argv)
{
    return atlas::content_tools::run(argc, argv, atlas::content_tools::cook, true);
}
