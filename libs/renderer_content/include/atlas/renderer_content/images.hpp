/**
 * @file
 * @brief Buffer-only image decoding with explicit output limits and allocator ownership.
 */
#pragma once
#include <atlas/result/result.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <optional>
#include <span>

namespace atlas::renderer_content
{
/// @brief Portable decode policy and payload failures.
enum class image_errc : std::uint8_t
{
    invalid_limits,  ///< Invalid decode policy.
    empty_extent,    ///< A dimension is zero.
    over_budget,     ///< Extent or decoded bytes exceed the budget.
    storage_mismatch ///< Storage is not exactly tight RGBA8.
};
using image_result = result<void, image_errc>; ///< Allocation-free payload check.

/// @brief Per-image limits checked before allocating decoded pixels.
struct image_limits
{
    std::uint32_t max_dimension = 16384; ///< Maximum supported width or height.
    std::size_t max_decoded_bytes = std::size_t{64} * 1024 * 1024; ///< RGBA8 output ceiling.
    std::optional<streaming::buffer_provider>
        pixel_storage{}; ///< Checked provider takes priority over the loader's trusted PMR.
    image_result try_validate() const noexcept; ///< Check budgets before decoding.
};

/// @brief Tight straight-alpha RGBA8; allocation policy stays alive until pixels are freed.
struct image_data
{
    explicit image_data(std::shared_ptr<std::pmr::memory_resource> resource =
                            {}); ///< Retain allocator before constructing pixels.
    image_data(const image_data&) =
        delete; ///< Share immutable payload ownership instead of copying.
    image_data&
    operator=(const image_data&) = delete; ///< Preserve allocator/storage destruction order.
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Retained thread-safe allocator.
    std::pmr::vector<std::byte> pixels;                ///< Top-to-bottom rows with no padding.
    std::uint32_t width = 0;                           ///< Decoded horizontal extent.
    std::uint32_t height = 0;                          ///< Decoded vertical extent.
    image_result
    try_validate(const image_limits& limits = {}) const noexcept; ///< Check tight RGBA8.
};

/// @brief Buffer decoder failures are independent from storage and dispatch.
enum class decode_errc : std::uint8_t
{
    invalid_input,  ///< Invalid encoded size.
    invalid_limits, ///< Limits cannot bound a decode.
    codec,          ///< Codec or native service failed.
    unsupported,    ///< Unsupported format or frame count.
    over_budget,    ///< Output exceeds reserved space.
    cancelled,      ///< Cooperative cancellation.
    out_of_memory,  ///< Pixel storage was refused before output publication.
    invalid_output  ///< Missing or malformed RGBA pixels.
};
using decoded_image =
    result<std::shared_ptr<const image_data>, decode_errc>; ///< Owned pixels or a decoder failure.

using prepared_image =
    result<std::shared_ptr<image_data>, decode_errc>; ///< Mutable pixels during decoding only.
/// @brief Check dimensions and reserve the full output before beginning conversion.
[[nodiscard]] prepared_image prepare_image(std::uint32_t width, std::uint32_t height,
                                           const image_limits& limits,
                                           std::shared_ptr<std::pmr::memory_resource> memory = {});

/// @brief Reentrant decoder interface; implementations may not open storage or retain input spans.
class image_decoder
{
  public:
    virtual ~image_decoder() = default; ///< Release after all accepted decodes finish.
    virtual decoded_image decode(std::span<const std::uint8_t> encoded, const image_limits& limits,
                                 std::shared_ptr<std::pmr::memory_resource> memory,
                                 std::stop_token stop)
        const = 0; ///< Check caps before output allocation and cooperate with cancellation.
};

/// @brief Select the native buffer-only decoder; SDK-free builds return an empty pointer.
std::shared_ptr<const image_decoder> make_image_decoder();
} // namespace atlas::renderer_content
