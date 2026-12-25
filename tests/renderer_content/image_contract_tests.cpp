/** @file @brief Portable image boundaries reject invalid layouts before native allocation. */
#include <atlas/renderer_content/images.hpp>
#include <gtest/gtest.h>

namespace atlas::renderer_content::tests
{
/// @brief Reject extreme dimensions before RGBA multiplication and require tight rows.
TEST(image_contract, reports_bounded_validation_errors)
{
    image_data image;
    const auto empty = image.try_validate();
    ASSERT_NE(empty.error_if(), nullptr);
    EXPECT_EQ(*empty.error_if(), image_errc::empty_extent);
    image.width = 0xffffffffU;
    image.height = 0xffffffffU;
    const auto invalid = image.try_validate({1, 0});
    ASSERT_NE(invalid.error_if(), nullptr);
    EXPECT_EQ(*invalid.error_if(), image_errc::invalid_limits);
    const auto huge = image.try_validate();
    ASSERT_NE(huge.error_if(), nullptr);
    EXPECT_EQ(*huge.error_if(), image_errc::over_budget);
    image.width = image.height = 1;
    const auto short_row = image.try_validate();
    ASSERT_NE(short_row.error_if(), nullptr);
    EXPECT_EQ(*short_row.error_if(), image_errc::storage_mismatch);
    image.pixels.resize(4);
    EXPECT_TRUE(image.try_validate({1, 4}).has_value());
}

/// @brief Output bytes must describe exactly one bounded tight RGBA image.
TEST(image_contract, validates_exact_storage_and_dimension_limits)
{
    image_data image;
    EXPECT_FALSE(image.try_validate().has_value());
    image.width = 2;
    image.height = 1;
    image.pixels.resize(8);
    EXPECT_TRUE(image.try_validate().has_value());
    EXPECT_FALSE(image.try_validate({1, 8}).has_value());
    EXPECT_FALSE(image.try_validate({2, 4}).has_value());
    image.pixels.push_back(std::byte{});
    EXPECT_FALSE(image.try_validate().has_value());
}

/// @brief Invalid decode policies are rejected even without an installed backend.
TEST(image_contract, rejects_empty_budgets)
{
    EXPECT_FALSE((image_limits{0, 4}.try_validate().has_value()));
    EXPECT_FALSE((image_limits{1, 0}.try_validate().has_value()));
}

/// @brief A refused pixel payload must not escape as a partly initialized image.
TEST(image_contract, refuses_pixel_storage_before_constructing_output)
{
    /// @brief Refuse pixel storage deterministically before any decoded image is published.
    struct refusing_allocator
    {
        void* try_acquire(std::size_t size, std::size_t) noexcept
        {
            requested = size;
            return nullptr;
        } ///< Reject exactly the requested pixel payload.

        void release(void*, std::size_t, std::size_t) noexcept
        {
            ++released;
        } ///< No storage exists.

        std::size_t requested{}; ///< Last requested extent.
        unsigned released{};     ///< Number of blocks returned.
    };

    const auto allocator = std::make_shared<refusing_allocator>();
    image_limits limits{2, 8};
    limits.pixel_storage = streaming::buffer_provider{allocator};
    const auto oversized = prepare_image(2, 2, limits);
    ASSERT_NE(oversized.error_if(), nullptr);
    EXPECT_EQ(*oversized.error_if(), decode_errc::over_budget);
    EXPECT_EQ(allocator->requested, 0U);
    const auto refused = prepare_image(2, 1, limits);
    ASSERT_NE(refused.error_if(), nullptr);
    EXPECT_EQ(*refused.error_if(), decode_errc::out_of_memory);
    EXPECT_EQ(allocator->requested, 8U);
    EXPECT_EQ(allocator->released, 0U);
    const auto accepted = prepare_image(2, 1, {2, 8});
    ASSERT_TRUE(accepted.has_value());
    EXPECT_TRUE((*accepted.value_if())->try_validate().has_value());
}
} // namespace atlas::renderer_content::tests
