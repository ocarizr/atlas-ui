/** @file @brief Runtime literal obfuscation preserves owned text and exact byte values. */
/// @brief Exercise the shipping expansion in every test configuration.
#define ATLAS_OBFUSCATE_LITERALS
#include <atlas/application/runtime_literal.hpp>
#include <gtest/gtest.h>

namespace atlas::application
{
/// @brief Decode narrow literals with no added terminator, including empty and binary strings.
TEST(runtime_literal, round_trips_text_bytes)
{
    EXPECT_EQ(ATLAS_RUNTIME_LITERAL("hello"), "hello");
    EXPECT_EQ(ATLAS_RUNTIME_LITERAL(""), "");
    EXPECT_EQ(ATLAS_RUNTIME_LITERAL("atlas\0\xc3\xa9"), (std::string{"atlas\0\xc3\xa9", 8}));
}
} // namespace atlas::application
