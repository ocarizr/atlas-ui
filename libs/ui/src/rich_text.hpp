/** @file @brief Shared editing and clipboard interval operations. */
#pragma once
#include <algorithm>
#include <atlas/ui/text_box.hpp>

namespace atlas::ui::detail
{
/// @brief Unselected edits start at the caret.
inline std::size_t selection_start(const input::text_entry& entry)
{
    return entry.selection().empty()
               ? entry.caret()
               : static_cast<std::size_t>(entry.selection().data() - entry.value().data());
}

/// @brief Count complete paragraph separators before an insertion point.
inline std::size_t paragraph(std::string_view text, std::size_t at)
{
    return static_cast<std::size_t>(std::ranges::count(text.substr(0, at), '\n'));
}

/// @brief Resolve inherited paragraph defaults for splicing.
inline std::vector<paragraph_style> paragraphs(const rich_text& rich, std::string_view text,
                                               const text_box_style& style)
{
    if (!rich.paragraphs.empty())
    {
        return rich.paragraphs;
    }

    return std::vector<paragraph_style>(paragraph(text, text.size()) + 1, {style.alignment, 0});
}

/// @brief Non-owning style lookup for the bounded draft, never retained in history.
using style_map = std::vector<const text_box_style*>;
/// @brief Expand sparse intervals into borrowed byte styles.
style_map expand(const rich_text& rich, std::size_t size, const text_box_style& base);
/// @brief Return minimal non-default overrides.
std::vector<text_run> compress(const style_map& styles, const text_box_style& base);
} // namespace atlas::ui::detail
