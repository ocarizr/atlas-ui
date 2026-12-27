/** @file @brief Bounded portable image payload validation. */
#include <atlas/renderer_content/images.hpp>

namespace atlas::renderer_content
{
/// @brief Keep native dimensions and payload arithmetic representable.
image_result image_limits::try_validate() const noexcept
{
    if (max_dimension == 0 || max_dimension > 16384 || max_decoded_bytes == 0)
    {
        return image_result::failure(image_errc::invalid_limits);
    }

    return image_result::success();
}

/// @brief Retain allocator lifetime ahead of pixel storage in member destruction order.
image_data::image_data(std::shared_ptr<std::pmr::memory_resource> resource)
    : memory(std::move(resource)),
      pixels(0, memory ? memory.get() : std::pmr::new_delete_resource())
{
}

/// @brief Reserve the decoded pixel extent before publishing writable storage.
prepared_image prepare_image(std::uint32_t width, std::uint32_t height, const image_limits& limits,
                             std::shared_ptr<std::pmr::memory_resource> memory)
{
    if (!limits.try_validate().has_value())
    {
        return prepared_image::failure(decode_errc::invalid_limits);
    }

    if (!width || !height || width > limits.max_dimension || height > limits.max_dimension ||
        std::uint64_t{width} * height * 4 > limits.max_decoded_bytes)
    {
        return prepared_image::failure(decode_errc::over_budget);
    }

    const auto size = std::size_t{width} * height * 4;
    if (limits.pixel_storage || !memory)
    {
        memory = limits.pixel_storage.value_or(streaming::buffer_provider{}).prepare(size);
        if (!memory)
        {
            return prepared_image::failure(decode_errc::out_of_memory);
        }
    }

    auto image = std::make_shared<image_data>(std::move(memory));
    image->width = width;
    image->height = height;
    image->pixels.resize(size);
    return prepared_image::success(std::move(image));
}

/// @brief Check output caps and exact tight RGBA8 size without overflowing host arithmetic.
image_result image_data::try_validate(const image_limits& limits) const noexcept
{
    if (auto policy = limits.try_validate(); !policy.has_value())
    {
        return policy;
    }

    if (width == 0 || height == 0)
    {
        return image_result::failure(image_errc::empty_extent);
    }

    if (width > limits.max_dimension || height > limits.max_dimension ||
        std::uint64_t{width} * height * 4 > limits.max_decoded_bytes)
    {
        return image_result::failure(image_errc::over_budget);
    }

    if (std::uint64_t{width} * height * 4 != pixels.size())
    {
        return image_result::failure(image_errc::storage_mismatch);
    }

    return image_result::success();
}
} // namespace atlas::renderer_content
