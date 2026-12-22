/** @file @brief SDK-free builds cannot authorize a native file selection. */
#include "project_commands.hpp"
#include <gtest/gtest.h>

namespace atlas::editor::tests
{
/// @brief Missing pickers return no path and never authorize an open, import or move.
TEST(unavailable_pickers, leave_all_file_choices_empty)
{
    EXPECT_FALSE(browse_project_location("initial"));
    EXPECT_FALSE(choose_project_descriptor());
    EXPECT_FALSE(choose_widget_document("initial"));
    EXPECT_FALSE(choose_asset_file("initial", false));
    EXPECT_FALSE(choose_asset_file("initial", true));
}
} // namespace atlas::editor::tests
