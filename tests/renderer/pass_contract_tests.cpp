/** @file @brief Immutable pass snapshots and portable pipeline validation. */
#include "checked_error.hpp"
#include <atlas/renderer/passes.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief Caller mutations cannot change an already published frame snapshot.
TEST(pass_contract, snapshot_copies_nested_packets)
{
    std::vector<pass_description> passes(1);
    passes[0].draws.resize(1);
    const auto copied = frame_plan::try_create(passes);
    ASSERT_TRUE(copied.has_value());
    const auto& snapshot = *copied.value_if();
    passes[0].draws[0].vertex_count = 99;
    EXPECT_EQ(snapshot.passes()[0].draws[0].vertex_count, 0U);
}

/// @brief Empty frames are rejected before backend interaction.
TEST(pass_contract, rejects_empty_frame)
{
    static_assert(!std::is_constructible_v<frame_plan, std::array<pass_description, 0>>);
    EXPECT_EQ(error_of(frame_plan::try_create({})), resource_errc::invalid_description);
}

/// @brief Custom shader entry points must be explicit identifiers.
TEST(pass_contract, rejects_invalid_shader_entry)
{
    pipeline_description description;
    description.program = shader_program::custom;
    description.source = "not compiled by portable validation";
    description.vertex_entry = "invalid entry";
    EXPECT_FALSE(description.valid());
}

/// @brief Resource and command quotas remain explicit rather than silently unbounded.
TEST(pass_contract, rejects_empty_capacities_and_unsupported_shader_inputs)
{
    pass_limits limits;
    limits.max_frames = 0;
    EXPECT_FALSE(limits.valid());
    pipeline_description description;
    description.program = shader_program::custom;
    EXPECT_FALSE(description.valid());
    description.source.resize(1024U * 1024 + 1, ' ');
    EXPECT_FALSE(description.valid());
}
} // namespace atlas::renderer::tests
