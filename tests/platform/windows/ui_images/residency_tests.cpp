/** @file @brief Resident placeholders, actual texture publication and logical GPU quotas. */
#include "../../../ui_images/image_test_support.hpp"
#include <atlas/ui/element_tree.hpp>
#include <atlas/ui_images/image_renderer.hpp>

namespace atlas::ui_images::tests
{
class residency_test : public cache_test
{
  protected:
    frame_payload frame(std::uint64_t key)
    {
        ui::element_tree tree;
        const auto node = tree.create();
        ui::paint_style style;
        style.fill = true;
        style.texture = key;
        tree.set_paint(node, style);
        tree.set_viewport({0, 0, 16, 16});
        const auto source = tree.snapshot();
        ui::layout_engine layout{workers.dispatcher()};
        ui::paint_engine paint{workers.dispatcher()};
        return {paint.calculate(source, layout.calculate(source)), cache.snapshot()};
    } ///< Produce immutable input without retaining a mutable tree.

    bool submit(image_renderer& images, const frame_payload& packet)
    {
        const auto completed = images.submit(packet, target, {16, 16});
        return completed.has_value() && resources.try_wait(*completed.value_if()).has_value();
    } ///< Only wait for an accepted submission.

    void TearDown() override
    {
        ASSERT_TRUE(graphics.try_wait_idle().has_value());
        const auto errors = graphics.try_debug_error_count();
        ASSERT_TRUE(errors.has_value());
        EXPECT_EQ(*errors.value_if(), 0);
    } ///< Validate native operations after every success or failure.

    renderer::device graphics{{renderer::adapter_preference::software}}; ///< WARP pixel reference.
    renderer::resource_store resources{graphics}; ///< Fence-retained native storage.
    renderer::pass_renderer passes{resources};    ///< Existing generic passes.
    renderer::texture_handle target{};            ///< Output.

    /// @brief Allocate a color target before the test body can use the fixture.
    void SetUp() override
    {
        const auto created_target =
            resources.try_create_texture({16, 16, renderer::texture_role::color_target});
        ASSERT_TRUE(created_target.has_value());
        target = *created_target.value_if();
    }

}; ///< Shared CPU fixture and one isolated GPU domain per fact.

/// @brief Pending/unknown keys draw an initialized fallback without blocking asset acquisition.
TEST_F(residency_test, MissingImageUsesGrayPlaceholder)
{
    image_renderer images{resources, passes, {1, 4, 1}};
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(images.ready());
    ASSERT_TRUE(submit(images, frame(999)));
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(pixels[0]), 128);
    EXPECT_EQ(std::to_integer<unsigned>(pixels[2]), 128);
    EXPECT_EQ(images.statistics().resident_bytes, 4);
}

/// @brief GPU readiness, rather than CPU decode completion, controls publication of a real view.
TEST_F(residency_test, PublishesBlueImageAfterUploadAndRespectsBudget)
{
    const auto admitted_key = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    settle(key);
    const auto packet = frame(key);
    image_renderer images{resources, passes, {1, 8, 1}};
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(submit(images, packet));
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(submit(images, packet));
    const auto pixels_result = resources.try_readback(target);
    ASSERT_TRUE(pixels_result.has_value());
    const auto& pixels = *pixels_result.value_if();
    EXPECT_EQ(std::to_integer<unsigned>(pixels[0]), 0);
    EXPECT_EQ(std::to_integer<unsigned>(pixels[2]), 255);
    EXPECT_EQ(images.statistics().resident_bytes, 8);
    EXPECT_LE(images.statistics().peak_resident_bytes, 8);
}

/// @brief An insufficient logical resident budget defers uploads while keeping the UI visible.
TEST_F(residency_test, QuotaDefersImageWithoutExceedingResidentBudget)
{
    const auto admitted_key = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    settle(key);
    image_renderer images{resources, passes, {1, 4, 1}};
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(submit(images, frame(key)));
    EXPECT_EQ(images.statistics().deferred, 1);
    EXPECT_EQ(images.statistics().resident_bytes, 4);
    const auto readback = resources.try_readback(target);
    ASSERT_TRUE(readback.has_value());
    EXPECT_EQ(std::to_integer<unsigned>((*readback.value_if())[0]), 128);
}

/// @brief A cancelled frame replaces previously resident content and releases its logical charge.
TEST_F(residency_test, CancelledImageRetiresAfterLastUseAndReturnsToPlaceholder)
{
    const auto admitted_key = cache.request({"pixel", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    settle(key);
    const auto old = frame(key);
    image_renderer images{resources, passes, {1, 8, 1}};
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(submit(images, old));
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(submit(images, old));
    EXPECT_EQ(images.statistics().drawn_images, 1);
    ASSERT_TRUE(cache.cancel(key).has_value());
    ASSERT_TRUE(submit(images, frame(key)));
    images.collect();
    EXPECT_EQ(images.statistics().resident_bytes, 4);
    EXPECT_EQ(images.statistics().drawn_images, 0);
    const auto readback_2 = resources.try_readback(target);
    ASSERT_TRUE(readback_2.has_value());
    EXPECT_EQ(std::to_integer<unsigned>((*readback_2.value_if())[0]), 128);
    EXPECT_TRUE(old.images.find(key)->pixels);
}

/// @brief Failed acquisition remains visible as a placeholder without creating an image upload.
TEST_F(residency_test, FailedAcquisitionDoesNotAllocateResidentImage)
{
    const auto admitted_key = cache.request({"missing", 0, 4}, {16, 4});
    ASSERT_TRUE(admitted_key.has_value());
    const auto key = *admitted_key.value_if();
    settle(key);
    image_renderer images{resources, passes};
    ASSERT_TRUE(graphics.try_wait_idle().has_value());
    ASSERT_TRUE(submit(images, frame(key)));
    EXPECT_EQ(images.statistics().images, 0);
    EXPECT_EQ(images.statistics().resident_bytes, 4);
    const auto readback_3 = resources.try_readback(target);
    ASSERT_TRUE(readback_3.has_value());
    EXPECT_EQ(std::to_integer<unsigned>((*readback_3.value_if())[0]), 128);
}
} // namespace atlas::ui_images::tests
