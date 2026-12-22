/** @file @brief Bounded portable image payload validation. */
#include <atlas/renderer_content/images.hpp>
#include <stdexcept>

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

/// @brief Preserve legacy decode policy diagnostics.
void image_limits::validate() const
{
    if (!try_validate().has_value())
    {
        throw std::invalid_argument("invalid image decode limits");
    }
}

/// @brief Retain allocator lifetime ahead of pixel storage in member destruction order.
image_data::image_data(std::shared_ptr<std::pmr::memory_resource> resource)
    : memory(std::move(resource)),
      pixels(0, memory ? memory.get() : std::pmr::new_delete_resource())
{
}

/// @brief Check output caps and exact tight RGBA8 size without overflowing host arithmetic.
image_result image_data::try_validate(image_limits limits) const noexcept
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

/// @brief Adapt a typed payload failure for legacy decoder and upload callers.
void image_data::validate(image_limits limits) const
{
    const auto checked = try_validate(limits);
    if (const auto* error = checked.error_if())
    {
        switch (*error)
        {
            case image_errc::invalid_limits:
                limits.validate();
                break;
            case image_errc::empty_extent:
                throw std::invalid_argument("empty image dimensions");
            case image_errc::over_budget:
                throw std::length_error("decoded image exceeds output limits");
            case image_errc::storage_mismatch:
                throw std::invalid_argument("image requires exact RGBA8 rows");
        }
    }
}
} // namespace atlas::renderer_content
