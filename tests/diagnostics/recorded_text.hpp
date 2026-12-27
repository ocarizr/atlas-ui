/** @file @brief Fixed-capacity storage for nonthrowing test logging callbacks. */
#pragma once
#include <algorithm>
#include <array>
#include <string_view>

namespace atlas::test_support
{
/// @brief Keep synchronous output alive for assertions without allocating inside a callback.
class recorded_text
{
  public:
    /// @brief Reject a complete write before copying any bytes if the capture is full.
    [[nodiscard]] bool append(std::string_view value) noexcept
    {
        if (value.size() > bytes_.size() - used_)
        {
            return false;
        }

        std::copy(value.begin(), value.end(), bytes_.data() + used_);
        used_ += value.size();
        return true;
    }

    /// @brief Replace the previous record with one field of the latest message.
    [[nodiscard]] bool assign(std::string_view value) noexcept
    {
        used_ = 0;
        return append(value);
    }

    /// @brief Borrow the captured bytes until the next write.
    [[nodiscard]] std::string_view view() const noexcept
    {
        return {bytes_.data(), used_};
    }

  private:
    std::array<char, 16384> bytes_{}; ///< One default message budget per fixture field.
    std::size_t used_ = 0;            ///< Number of bytes copied so far.
};
} // namespace atlas::test_support
