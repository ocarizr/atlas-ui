/** @file @brief Shared executable composition for the game and editor graphics foundation. */
#pragma once
#include <atlas/application/entry_point.hpp>
#include <string_view>

namespace atlas::application
{
/// @brief Optionally start an authored UI using its stable catalog identity.
int run_renderer_host(application_kind kind, int argc, char** argv,
                      std::string_view startup_ui = {});
} // namespace atlas::application
