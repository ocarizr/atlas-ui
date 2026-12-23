/** @file @brief Share explicit fixture failures between the UI content benchmark entry points. */
#pragma once
#include <array>
#include <atlas/ui_content/link_validation.hpp>
#include <format>

namespace atlas::ui_content
{
using benchmark_status = result<void, std::string>; ///< Owned diagnostic returned to the CLI.

/// @brief Format only failures, outside timing and allocation measurement.
inline benchmark_status fixture_links(std::string_view fixture, const link_result& links)
{
    if (const auto* error = links.error_if())
    {
        constexpr std::array reasons{"limit",   "invalid", "duplicate",
                                     "unknown", "cycle",   "unreachable"};
        return benchmark_status::failure(
            std::format("{} link rejected ({}): id='{}' field={} index={}", fixture,
                        reasons.at(static_cast<std::size_t>(error->code)), error->id, error->field,
                        error->index));
    }

    return benchmark_status::success();
}
} // namespace atlas::ui_content
