/** @file @brief Bounded identifiers, finite scalars and canonical UTF-8 input validation. */
#include "schema_state.hpp"

namespace atlas::mvvm
{
/// @brief Validate Unicode scalar sequences without replacement or locale-dependent decoding.
std::optional<std::size_t> invalid_text_byte(std::string_view text) noexcept
{
    for (std::size_t i = 0; i < text.size();)
    {
        const auto start = i;
        const auto first = static_cast<unsigned char>(text[i++]);
        std::uint32_t point = first;
        unsigned remaining = 0;
        std::uint32_t minimum = 0;
        if (first >= 0xc2 && first <= 0xdf)
        {
            point = first & 0x1fU;
            remaining = 1;
            minimum = 0x80;
        }
        else if (first >= 0xe0 && first <= 0xef)
        {
            point = first & 0xfU;
            remaining = 2;
            minimum = 0x800;
        }
        else if (first >= 0xf0 && first <= 0xf4)
        {
            point = first & 7U;
            remaining = 3;
            minimum = 0x10000;
        }
        else if (first >= 0x80)
        {
            return start;
        }

        if (remaining > text.size() - i)
        {
            return start;
        }

        while (remaining--)
        {
            const auto c = static_cast<unsigned char>(text[i++]);
            if ((c & 0xc0U) != 0x80U)
            {
                return i - 1;
            }

            point = (point << 6U) | (c & 0x3fU);
        }

        if (point < minimum || point > 0x10ffff || (point >= 0xd800 && point <= 0xdfff) ||
            (point < 32 && point != 9 && point != 10 && point != 13) || point == 0xfffe ||
            point == 0xffff)
        {
            return start;
        }
    }

    return std::nullopt;
}

/// @brief Validate borrowed content without copying it into a runtime value.
bool validate_text(std::string_view text, std::size_t max_bytes) noexcept
{
    return text.size() <= max_bytes && !invalid_text_byte(text);
}

/// @brief Variant order is the public scalar type order.
value_type type_of(const value& data) noexcept
{
    return static_cast<value_type>(data.index());
}
} // namespace atlas::mvvm
