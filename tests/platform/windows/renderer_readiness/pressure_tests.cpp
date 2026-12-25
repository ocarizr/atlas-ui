/** @file @brief Bounded repeated allocation/upload/retirement returns logical occupancy to zero. */
#include "resource_test_support.hpp"

namespace atlas::renderer::tests
{
/// @brief Small admission quotas stay reusable instead of accumulating retired resources/staging.
TEST_F(resource_test, repeated_pressure_reclaims_resources_descriptors_and_uploads)
{
    const std::array<std::byte, 16> rgba{};
    for (std::size_t round = 0; round < 24; ++round)
    {
        completion_token done{};
        for (std::size_t index = 0; index < 2; ++index)
        {
            const auto texture_result = resources.try_create_texture({2, 2});
            ASSERT_TRUE(texture_result.has_value());
            const auto texture = *texture_result.value_if();
            const auto view_result = resources.try_create_view(texture);
            ASSERT_TRUE(view_result.has_value());
            const auto view = *view_result.value_if();
            const auto issued = resources.try_upload(texture, rgba);
            ASSERT_TRUE(issued.has_value());
            done = *issued.value_if();
            ASSERT_TRUE(resources.try_release(view).has_value());
            ASSERT_TRUE(resources.try_release(texture).has_value());
        }

        ASSERT_TRUE(resources.try_wait(done).has_value());
        ASSERT_TRUE(resources.try_collect().has_value());
        const auto state_result = resources.try_statistics();
        ASSERT_TRUE(state_result.has_value());
        const auto state = *state_result.value_if();
        EXPECT_EQ(state.live_resources, 0U);
        EXPECT_EQ(state.retired_resources, 0U);
        EXPECT_EQ(state.live_descriptors, 0U);
        EXPECT_EQ(state.retired_descriptors, 0U);
        EXPECT_EQ(state.staging_bytes, 0U);
        EXPECT_EQ(state.allocation_bytes, 0U);
    }
}
} // namespace atlas::renderer::tests
