/** @file @brief Bounded ASCII tag and scalar UTF-8 checks. */
#include "fields.hpp"

namespace atlas::localization::detail
{
/// @brief Report the first invalid byte, or the end position for a missing subtag.
validation_result check_tag(std::string_view tag, catalog_operation operation,
                            std::size_t table) noexcept
{
    const auto fail = [&](catalog_errc code, std::size_t offset) noexcept
    {
        return validation_result::failure(catalog_error{
            code, operation, table, catalog_error::absent, catalog_error::absent, offset});
    };
    if (tag.size() < 2 || tag.size() > 63)
    {
        return fail(catalog_errc::tag_length, tag.size() < 2 ? tag.size() : 63);
    }

    unsigned segment = 0;
    bool first = true;
    for (std::size_t i = 0; i < tag.size(); ++i)
    {
        const char ch = fold(tag[i]);
        if (ch == '-')
        {
            if (!segment || (first && segment < 2))
            {
                return fail(catalog_errc::invalid_subtag, i);
            }

            segment = 0;
            first = false;
        }
        else
        {
            const bool letter = ch >= 'a' && ch <= 'z';
            if ((!letter && (first || ch < '0' || ch > '9')) || ++segment > 8)
            {
                return fail(catalog_errc::invalid_subtag, i);
            }
        }
    }

    return segment ? validation_result::success() : fail(catalog_errc::empty_subtag, tag.size());
}

/// @brief Locate malformed sequences without constructing diagnostic text.
validation_result check_text(std::string_view value, std::size_t limit, catalog_operation operation,
                             std::size_t table, std::size_t entry, std::size_t form) noexcept
{
    const auto fail = [&](catalog_errc code, std::size_t offset) noexcept
    {
        return validation_result::failure(
            catalog_error{code, operation, table, entry, form, offset});
    };
    if (value.size() > limit)
    {
        return fail(catalog_errc::text_limit, limit);
    }

    for (std::size_t i = 0; i < value.size();)
    {
        const auto start = i;
        const auto first = static_cast<unsigned char>(value[i++]);
        if (first > 0 && first < 128)
        {
            continue;
        }

        unsigned extra = 0;
        std::uint32_t code = 0, minimum = 0;
        if (first >= 0xc2 && first <= 0xdf)
        {
            extra = 1;
            code = first & 31U;
            minimum = 128;
        }
        else if (first >= 0xe0 && first <= 0xef)
        {
            extra = 2;
            code = first & 15U;
            minimum = 2048;
        }
        else if (first >= 0xf0 && first <= 0xf4)
        {
            extra = 3;
            code = first & 7U;
            minimum = 65536;
        }
        else
        {
            return fail(catalog_errc::invalid_utf8, start);
        }

        if (extra > value.size() - i)
        {
            return fail(catalog_errc::truncated_utf8, start);
        }

        for (unsigned part = 0; part < extra; ++part)
        {
            const auto next = static_cast<unsigned char>(value[i++]);
            if ((next & 0xc0U) != 0x80U)
            {
                return fail(catalog_errc::invalid_continuation, i - 1);
            }

            code = (code << 6U) | (next & 63U);
        }

        if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        {
            return fail(catalog_errc::invalid_scalar, start);
        }
    }

    return validation_result::success();
}
} // namespace atlas::localization::detail
