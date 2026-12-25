/** @file @brief Resource configuration rejects invalid requests before native allocation. */
#include <atlas/renderer/resources.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer::tests
{
/// @brief Zero sizes and unsupported texture extents are rejected independently of backend support.
TEST(resource_contract_tests, validates_resource_descriptions)
{
    EXPECT_FALSE(buffer_description{}.valid());
    EXPECT_TRUE((buffer_description{1}.valid()));
    EXPECT_FALSE(texture_description{}.valid());
    EXPECT_FALSE((texture_description{16385, 1}.valid()));
    EXPECT_TRUE((texture_description{7, 3}.valid()));
}

/// @brief All bounded registries and staging capacities must be positive.
TEST(resource_contract_tests, rejects_zero_capacity)
{
    resource_limits limits;
    limits.max_resources = 0;
    EXPECT_FALSE(limits.valid());
}

/// @brief Reject invalid mip chains and incompatible role/format combinations.
TEST(resource_contract_tests, bounds_format_and_mip_chain)
{
    const texture_description atlas{7, 3, texture_role::sampled, texture_format::r8_unorm, 3};
    EXPECT_TRUE(atlas.valid());
    const auto payload = atlas.try_payload_size();
    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(*payload.value_if(), 25U);
    const auto invalid = texture_description{}.try_payload_size();
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), resource_errc::invalid_description);
    EXPECT_FALSE(
        (texture_description{7, 3, texture_role::sampled, texture_format::r8_unorm, 4}.valid()));
    EXPECT_FALSE(
        (texture_description{7, 3, texture_role::color_target, texture_format::r8_unorm}.valid()));
}
} // namespace atlas::renderer::tests
