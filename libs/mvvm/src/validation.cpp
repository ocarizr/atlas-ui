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
void validate_text(std::string_view text, std::size_t max_bytes)
{
    if (text.size() > max_bytes)
    {
        throw std::overflow_error("MVVM text byte limit exhausted");
    }

    if (invalid_text_byte(text))
    {
        detail::reject_value(schema_errc::invalid_text);
    }
}

/// @brief Variant order is the public scalar type order.
value_type type_of(const value& data) noexcept
{
    return static_cast<value_type>(data.index());
}

namespace detail
{
/// @brief Allocate a runtime instance identity.
std::uint64_t next_identity()
{
    const auto id = try_next_identity();
    if (!id)
    {
        reject_value(schema_errc::identity_limit);
    }

    return *id;
}

[[noreturn]] void reject_scalar(schema_errc code); ///< Runtime scalar diagnostics.

/// @brief Report checked validation errors to legacy consumers.
[[noreturn]] void reject_value(schema_errc code)
{
    if (code == schema_errc::identity_limit)
    {
        throw std::overflow_error("MVVM identities exhausted");
    }

    if (code == schema_errc::name_length)
    {
        throw std::invalid_argument("MVVM name requires 1..128 identifier bytes");
    }

    if (code == schema_errc::identifier)
    {
        throw std::invalid_argument("invalid MVVM identifier");
    }

    if (code == schema_errc::invalid_text)
    {
        throw std::invalid_argument("invalid MVVM UTF-8");
    }

    reject_scalar(code);
}

/// @brief Validate runtime command values at the existing public boundary.
void validate_value(const value& data, std::size_t max_text)
{
    if (const auto error = check_value(data, max_text))
    {
        reject_value(error->code);
    }
}

/// @brief Preserve runtime scalar failures.
[[noreturn]] void reject_scalar(schema_errc code)
{
    if (code == schema_errc::invalid_value)
    {
        throw std::invalid_argument("invalid MVVM value");
    }

    if (code == schema_errc::nonfinite)
    {
        throw std::invalid_argument("MVVM numbers must be finite");
    }
    else
    {
        throw std::overflow_error("MVVM text limit exhausted");
    }
}

} // namespace detail
} // namespace atlas::mvvm
