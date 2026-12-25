/** @file @brief Checked geometry extraction keeps optional failures explicit in every fixture. */
#pragma once
#include <atlas/ui/layout_snapshot.hpp>
#include <gtest/gtest.h>

namespace atlas::ui::tests
{
/// @brief Missing geometry fails the fact before any rectangle is dereferenced.
inline layout_geometry require_geometry(const std::optional<layout_geometry>& value)
{
    if (!value)
    {
        ADD_FAILURE() << "expected a complete UI layout geometry value";
        return {};
    }

    return *value;
}
} // namespace atlas::ui::tests
