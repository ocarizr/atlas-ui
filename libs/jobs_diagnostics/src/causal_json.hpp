/** @file @brief UTF-8 validation and JSON string escaping for caller-owned causal export. */
#pragma once
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <string_view>

namespace atlas::jobs_diagnostics::detail
{
/// @brief Emit a validated nonnegative nanosecond offset as exact decimal microseconds.
inline void microseconds(std::ostream& out, std::int64_t nanoseconds)
{
    const auto fraction = nanoseconds % 1000;
    out << nanoseconds / 1000 << '.' << fraction / 100 << (fraction / 10) % 10 << fraction % 10;
}

/// @brief Reject truncated, overlong, surrogate and out-of-range UTF-8 encodings.
inline bool valid_utf8(std::string_view text)
{
    std::uint32_t value = 0, minimum = 0;
    unsigned remaining = 0;
    for (const unsigned char byte : text)
    {
        if (remaining)
        {
            if ((byte & 0xc0U) != 0x80U)
            {
                return false;
            }

            value = (value << 6U) | (byte & 0x3fU);
            if (--remaining == 0 &&
                (value < minimum || value > 0x10ffffU || (value >= 0xd800U && value <= 0xdfffU)))
            {
                return false;
            }
        }
        else if (byte < 0x80U)
        {
            continue;
        }
        else if (byte >= 0xc2U && byte <= 0xdfU)
        {
            remaining = 1;
            value = byte & 0x1fU;
            minimum = 0x80;
        }
        else if (byte >= 0xe0U && byte <= 0xefU)
        {
            remaining = 2;
            value = byte & 0x0fU;
            minimum = 0x800;
        }
        else if (byte >= 0xf0U && byte <= 0xf4U)
        {
            remaining = 3;
            value = byte & 0x07U;
            minimum = 0x10000;
        }
        else
        {
            return false;
        }
    }

    return remaining == 0;
}

/// @brief Escape JSON control bytes while preserving validated multibyte labels.
inline void quoted(std::ostream& out, std::string_view text)
{
    if (!valid_utf8(text))
    {
        throw std::invalid_argument{"Causal trace labels must be valid UTF-8"};
    }

    constexpr char hex[] = "0123456789abcdef";
    out << '"';
    for (const unsigned char byte : text)
    {
        if (byte == '"' || byte == '\\')
        {
            out << '\\' << static_cast<char>(byte);
        }
        else if (byte < 32U)
        {
            out << "\\u00" << hex[byte >> 4U] << hex[byte & 15U];
        }
        else
        {
            out << static_cast<char>(byte);
        }
    }

    out << '"';
}
} // namespace atlas::jobs_diagnostics::detail
