/** @file @brief WARP pixel and GPU fence checks for real shaped text and atlas pages. */
#include <atlas/ui_text/paint.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_text::tests
{
/// @brief Draw a real label, retire its atlas immediately, and verify readback after its fence.
TEST(native_text, DrawsThroughOrderedPaintAndRetiresAtlasAfterSubmission)
{
    auto created = renderer::device::try_create({renderer::adapter_preference::software});
    ASSERT_NE(created.value_if(), nullptr);
    auto& device = **created.value_if();
    auto store = renderer::resource_store::try_create(device);
    ASSERT_NE(store.value_if(), nullptr);
    auto& resources = **store.value_if();
    renderer::pass_renderer passes{resources};
    auto rendering = ui_renderer::paint_renderer::create(resources, passes);
    ASSERT_NE(rendering.value_if(), nullptr);
    auto& painter = **rendering.value_if();
    const auto target =
        resources.try_create_texture({128, 48, renderer::texture_role::color_target});
    ASSERT_NE(target.value_if(), nullptr);
    auto shaped = shape({.text = "Atlas", .size = 24});
    ASSERT_NE(shaped.value_if(), nullptr);
    const std::array labels{std::move(*shaped.value_if())};
    const auto candidate = glyph_atlas::pack(labels, {64, 2});
    ASSERT_NE(candidate.value_if(), nullptr);
    const auto& packed = **candidate.value_if();
    auto upload = uploaded_atlas::create(resources, packed, 900);
    ASSERT_NE(upload.value_if(), nullptr);
    auto atlas = std::move(*upload.value_if());
    ASSERT_TRUE(device.try_wait_idle().has_value());
    const auto ready = atlas->ready();
    ASSERT_NE(ready.value_if(), nullptr);
    ASSERT_TRUE(*ready.value_if());
    const auto bindings = atlas->bindings();
    ASSERT_NE(bindings.value_if(), nullptr);
    auto painted =
        glyph_quads(packed, {.origin = {4, 4}, .clip = {0, 0, 46, 48}, .first_texture_key = 900});
    ASSERT_NE(painted.value_if(), nullptr);
    auto& quads = *painted.value_if();
    ASSERT_FALSE(quads.empty());
    auto offscreen = quads.front();
    offscreen.clip = {130, 0, 20, 48};
    offscreen.texture = 999;
    quads.push_back(offscreen);
    const auto fence = painter.submit_quads({{0, 0, 128, 48}, quads}, *target.value_if(), {128, 48},
                                            *bindings.value_if());
    atlas.reset();
    ASSERT_NE(fence.value_if(), nullptr);
    ASSERT_TRUE(resources.try_wait(*fence.value_if()).has_value());
    const auto readback = resources.try_readback(*target.value_if());
    ASSERT_NE(readback.value_if(), nullptr);
    const auto& pixels = *readback.value_if();
    std::size_t bright = 0;
    for (std::size_t i = 0; i < pixels.size(); i += 4)
    {
        if (std::to_integer<int>(pixels[i]) > 100)
        {
            EXPECT_LT((i / 4) % 128, 46U);
            ++bright;
        }
    }

    EXPECT_GT(bright, 20U);
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto stats = resources.try_statistics();
    ASSERT_NE(stats.value_if(), nullptr);
    EXPECT_EQ(stats.value_if()->live_descriptors, 0U);
    EXPECT_EQ(stats.value_if()->retired_descriptors, 0U);
    const auto errors = device.try_debug_error_count();
    ASSERT_NE(errors.value_if(), nullptr);
    EXPECT_EQ(*errors.value_if(), 0U);
}

/// @brief A partially admitted atlas rolls back its page handles after GPU quota failure.
TEST(native_text, RollsBackUploadsUnderDescriptorPressure)
{
    auto created = renderer::device::try_create({renderer::adapter_preference::software});
    ASSERT_NE(created.value_if(), nullptr);
    auto& device = **created.value_if();
    auto store = renderer::resource_store::try_create(device, {.max_descriptors = 1});
    ASSERT_NE(store.value_if(), nullptr);
    auto& resources = **store.value_if();
    text_layout label;
    label.bitmaps = {{2, 2, {100, 100, 100, 100}}, {2, 2, {200, 200, 200, 200}}};
    label.glyphs = {{{0, 0, 2, 2}, 0}, {{3, 0, 2, 2}, 1}};
    const auto candidate = glyph_atlas::pack(std::span{&label, 1}, {4, 2});
    ASSERT_NE(candidate.value_if(), nullptr);
    const auto& atlas = **candidate.value_if();
    ASSERT_EQ(atlas.pages().size(), 2U);
    const auto overflow = uploaded_atlas::create(resources, atlas, UINT64_MAX);
    ASSERT_NE(overflow.error_if(), nullptr);
    EXPECT_EQ(*overflow.error_if(), renderer::resource_errc::invalid_description);
    const auto before = resources.try_statistics();
    ASSERT_NE(before.value_if(), nullptr);
    EXPECT_EQ(before.value_if()->live_resources, 0U);
    const auto rejected = uploaded_atlas::create(resources, atlas, 1);
    ASSERT_NE(rejected.error_if(), nullptr);
    EXPECT_EQ(*rejected.error_if(), renderer::resource_errc::capacity_exceeded);
    ASSERT_TRUE(device.try_wait_idle().has_value());
    ASSERT_TRUE(resources.try_collect().has_value());
    const auto stats = resources.try_statistics();
    ASSERT_NE(stats.value_if(), nullptr);
    EXPECT_EQ(stats.value_if()->live_resources, 0U);
    EXPECT_EQ(stats.value_if()->retired_resources, 0U);
    EXPECT_EQ(stats.value_if()->live_descriptors, 0U);
    const auto errors = device.try_debug_error_count();
    ASSERT_NE(errors.value_if(), nullptr);
    EXPECT_EQ(*errors.value_if(), 0U);
}
} // namespace atlas::ui_text::tests
