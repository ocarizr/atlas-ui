/** @file @brief Unicode scalar validation and bounded text drafts. */
#include <algorithm>
#include <array>
#include <atlas/input/text_entry.hpp>
#include <utility>

namespace atlas::input
{
namespace
{
/// @brief UTF-8 continuation bytes are never caret positions.
bool continuation(char value)
{
    return (static_cast<unsigned char>(value) & 0xc0) == 0x80;
}

/// @brief Move left across a complete scalar, clamping at the start.
std::size_t previous(std::string_view text, std::size_t position)
{
    if (position > 0)
    {
        --position;
        while (position > 0 && continuation(text[position]))
        {
            --position;
        }
    }

    return position;
}

/// @brief Move right across a complete scalar, clamping at the end.
std::size_t next_scalar(std::string_view text, std::size_t position)
{
    if (position < text.size())
    {
        ++position;
        while (position < text.size() && continuation(text[position]))
        {
            ++position;
        }
    }

    return position;
}
} // namespace

/// @brief Retain byte and line bounds for an ordinary field replacement.
text_status text_entry::begin(std::string_view value)
{
    return begin(value, max_bytes_, lines_);
}

/// @brief Reuse scalar admission to reject overlong, surrogate and truncated UTF-8 source text.
text_status text_entry::begin(std::string_view value, std::size_t max_bytes, text_lines lines)
{
    if (!max_bytes)
    {
        return text_status::invalid_capacity;
    }

    if (value.size() > max_bytes)
    {
        return text_status::capacity_exceeded;
    }

    text_entry candidate{max_bytes, lines};
    for (std::size_t i = 0; i < value.size();)
    {
        const auto lead = static_cast<unsigned char>(value[i++]);
        if (lines == text_lines::multiple && lead == '\r' && i < value.size() && value[i] == '\n')
        {
            ++i;
        }

        std::size_t extra = 0;
        char32_t scalar = lead;
        char32_t minimum = 0;
        if (lead >= 0xc2 && lead <= 0xdf)
        {
            extra = 1;
            scalar = lead & 0x1f;
            minimum = 0x80;
        }
        else if (lead >= 0xe0 && lead <= 0xef)
        {
            extra = 2;
            scalar = lead & 0xf;
            minimum = 0x800;
        }
        else if (lead >= 0xf0 && lead <= 0xf4)
        {
            extra = 3;
            scalar = lead & 7;
            minimum = 0x10000;
        }
        else if (lead >= 0x80)
        {
            return text_status::invalid_utf8;
        }

        for (std::size_t j = 0; j < extra; ++j)
        {
            if (i == value.size() || (static_cast<unsigned char>(value[i]) & 0xc0) != 0x80)
            {
                return text_status::invalid_utf8;
            }

            scalar = (scalar << 6) | (static_cast<unsigned char>(value[i++]) & 0x3f);
        }

        if (scalar < minimum || scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff))
        {
            return text_status::invalid_utf8;
        }

        // Re-encoding validated UTF-8 never expands it, and CRLF contracts to LF.
        if (!candidate.append(scalar))
        {
            return text_status::invalid_control;
        }
    }

    *this = std::move(candidate);
    return text_status::ok;
}

/// @brief An empty field always fits its admitted policy.
void text_entry::clear() noexcept
{
    text_.clear();
    caret_ = anchor_ = 0;
}

/// @brief Admit a complete printable scalar only when its UTF-8 bytes fit.
bool text_entry::append(char32_t scalar)
{
    if (lines_ == text_lines::multiple && scalar == U'\r')
    {
        scalar = U'\n';
    }

    const bool line_control =
        lines_ == text_lines::multiple && (scalar == U'\n' || scalar == U'\t');
    if ((!line_control && scalar < 0x20) || (scalar >= 0x7f && scalar <= 0x9f) ||
        scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff))
    {
        return false;
    }

    std::array<char, 4> encoded{};
    std::size_t count = 1;
    if (scalar < 0x80)
    {
        encoded[0] = static_cast<char>(scalar);
    }
    else
    {
        count = scalar < 0x800 ? 2U : scalar < 0x10000 ? 3U : 4U;
        auto rest = scalar;
        for (auto i = count - 1; i > 0; --i)
        {
            encoded[i] = static_cast<char>(0x80 | (rest & 0x3f));
            rest >>= 6;
        }

        encoded[0] = static_cast<char>((count == 2 ? 0xc0 : count == 3 ? 0xe0 : 0xf0) | rest);
    }

    return replace({encoded.data(), count});
}

/// @brief Exchanging the byte range never admits a partial paste.
bool text_entry::replace(std::string_view valid_text)
{
    const auto [first, last] = std::minmax(caret_, anchor_);
    if (valid_text.size() > max_bytes_ - (text_.size() - (last - first)))
    {
        return false;
    }

    text_.replace(first, last - first, valid_text);
    caret_ = anchor_ = first + valid_text.size();
    return true;
}

/// @brief Validate the whole supplied UTF-8 clip even if its prefix would fit.
bool text_entry::replace_selection(std::string_view text)
{
    text_entry checked;
    return checked.begin(text, max_bytes_, lines_) == text_status::ok && replace(checked.value());
}

/// @brief Remove the selection or the complete scalar before the caret.
void text_entry::backspace()
{
    if (caret_ == anchor_)
    {
        anchor_ = previous(text_, caret_);
    }

    (void)replace({});
}

/// @brief Remove the selection or the complete scalar after the caret.
void text_entry::erase()
{
    if (caret_ == anchor_)
    {
        anchor_ = next_scalar(text_, caret_);
    }

    (void)replace({});
}

/// @brief Extend from the fixed anchor or collapse a selection in the motion direction.
void text_entry::move(text_motion motion, bool extend) noexcept
{
    switch (motion)
    {
        case text_motion::left:
            caret_ =
                !extend && caret_ != anchor_ ? std::min(caret_, anchor_) : previous(text_, caret_);
            break;
        case text_motion::right:
            caret_ = !extend && caret_ != anchor_ ? std::max(caret_, anchor_)
                                                  : next_scalar(text_, caret_);
            break;
        case text_motion::start:
            caret_ = 0;
            break;
        case text_motion::end:
            caret_ = text_.size();
            break;
    }

    if (!extend)
    {
        anchor_ = caret_;
    }
}

/// @brief Select the whole bounded draft without copying it.
void text_entry::select_all() noexcept
{
    anchor_ = 0;
    caret_ = text_.size();
}

/// @brief Report the UTF-8 byte offset used for presentation.
std::size_t text_entry::caret() const noexcept
{
    return caret_;
}

/// @brief Expose the selected span without leaking a mutable source buffer.
std::string_view text_entry::selection() const noexcept
{
    const auto [first, last] = std::minmax(caret_, anchor_);
    return std::string_view{text_}.substr(first, last - first);
}

/// @brief Borrow the current private draft without copying or allocating.
std::string_view text_entry::value() const noexcept
{
    return text_;
}
} // namespace atlas::input
