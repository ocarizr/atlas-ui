/** @file @brief GoogleTest asset fixtures with isolated RAII directories. */
#pragma once
#include "temporary_directory.hpp"
#include <gtest/gtest.h>

namespace atlas::streaming::tests
{
/// @brief Report setup failure before a test attempts any I/O.
class temporary_assets final : public temporary_directory
{
  public:
    temporary_assets()
    {
        EXPECT_FALSE(path().empty()) << "Cannot create an isolated temporary directory";
    } ///< Require an isolated scenario path.

    /// @brief Write the shared four-byte test payload.
    void write() const
    {
        ASSERT_FALSE(path().empty());
        std::ofstream file{path(), std::ios::binary};
        file << "ABCD";
        file.close();
        ASSERT_TRUE(file) << "Cannot prepare the test asset";
    }
};
} // namespace atlas::streaming::tests
