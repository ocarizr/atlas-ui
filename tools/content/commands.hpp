/** @file @brief Process entry and command dispatch for the offline content tools. */
#pragma once
#include "content_build.hpp"

namespace atlas::content_tools
{
/// @brief Cook only the explicit roots from the command line.
void cook(const arguments& args);

/// @brief Shared help, argument validation and failure-to-exit-status translation.
int run(int argc, char** argv, void (*command)(const arguments&), bool cooking);
} // namespace atlas::content_tools
