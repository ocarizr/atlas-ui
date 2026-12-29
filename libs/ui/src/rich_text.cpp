/** @file @brief Validated scalar ranges and transactional formatting operations. */
#include "rich_text.hpp"

namespace atlas::ui
{
namespace
{
/// @brief Reject invalid font names and non-finite or out-of-range style values.
bool valid_style(const text_box_style& style)
{
    input::text_entry probe;
    return !style.family.empty() && !style.fallback.empty() &&
           probe.begin(style.family, 256, input::text_lines::single) == input::text_status::ok &&
           probe.begin(style.fallback) == input::text_status::ok && style.size >= 1 &&
           style.size <= 256 && style.weight >= 1 && style.weight <= 999 &&
           style.alignment <= paragraph_alignment::end &&
           std::ranges::all_of(style.color,
                               [](float channel)
                               {
                                   return channel >= 0 && channel <= 1;
                               });
}

/// @brief Keep layout gaps bounded in logical units.
bool valid_paragraph(paragraph_style style)
{
    return style.alignment <= paragraph_alignment::end && style.spacing >= 0 &&
           style.spacing <= 4096;
}
} // namespace

/// @brief Validate against the exact text used for runtime offsets.
bool valid_text_box(const text_box_options& options)
{
    input::text_entry probe;
    const auto lines = options.multiline ? input::text_lines::multiple : input::text_lines::single;
    if ((options.wrap && !options.multiline) || !valid_style(options.style) ||
        probe.begin(options.placeholder, 4096, lines) != input::text_status::ok ||
        probe.begin(options.value) != input::text_status::ok)
    {
        return false;
    }

    if (!options.rich)
    {
        return true;
    }

    const auto text = probe.value();
    const auto boundary = [&](std::size_t at)
    {
        return at == text.size() ||
               (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xc0) != 0x80);
    };
    std::size_t end = 0;
    for (const auto& run : options.rich->runs)
    {
        if (!run.length || run.start < end || !boundary(run.start) ||
            run.length > text.size() - run.start || !boundary(run.start + run.length) ||
            !valid_style(run.style))
        {
            return false;
        }

        end = run.start + run.length;
    }

    const auto& paragraphs = options.rich->paragraphs;
    return paragraphs.empty() || (paragraphs.size() == detail::paragraph(text, text.size()) + 1 &&
                                  std::ranges::all_of(paragraphs, valid_paragraph));
}

namespace detail
{
/// @brief Scalar-aligned ranges can be spliced at validated entry byte offsets.
style_map expand(const rich_text& rich, std::size_t size, const text_box_style& base)
{
    style_map result(size, &base);
    for (const auto& run : rich.runs)
    {
        std::fill_n(result.begin() + run.start, run.length, &run.style);
    }

    return result;
}

/// @brief Merge equivalent neighbors and leave inherited gaps implicit.
std::vector<text_run> compress(const style_map& styles, const text_box_style& base)
{
    std::vector<text_run> result;
    for (std::uint32_t i = 0; i < styles.size();)
    {
        const auto start = i++;
        while (i < styles.size() && *styles[i] == *styles[start])
        {
            ++i;
        }

        if (*styles[start] != base)
        {
            result.push_back({start, i - start, *styles[start]});
        }
    }

    return result;
}
} // namespace detail

/// @brief Infer the replaced interval from selection and caret, even for repeated text.
text_box::snapshot text_box::replacement(input::text_entry next,
                                         const text_box_options* pasted) const
{
    snapshot result{std::move(next)};
    if (!draft_.rich)
    {
        return result;
    }

    const auto before = draft_.entry.value();
    const auto after = result.entry.value();
    const auto start = std::min(detail::selection_start(draft_.entry), result.entry.caret());
    const auto added = result.entry.caret() - start;
    const auto end = before.size() - (after.size() - result.entry.caret());
    if (start == end && !added)
    {
        return draft_;
    }

    auto& rich = result.rich.emplace();
    const auto& base = options_.style;
    auto styles = detail::expand(*draft_.rich, before.size(), base);
    const auto* typing = &base;
    if (!styles.empty())
    {
        typing = styles[start && draft_.entry.selection().empty() ? start - 1 : start];
    }

    if (draft_.typing)
    {
        typing = &*draft_.typing;
    }

    const auto inserted = pasted ? detail::expand(*pasted->rich, added, pasted->style)
                                 : detail::style_map(added, typing);
    styles.erase(styles.begin() + static_cast<std::ptrdiff_t>(start),
                 styles.begin() + static_cast<std::ptrdiff_t>(end));
    styles.insert(styles.begin() + static_cast<std::ptrdiff_t>(start), inserted.begin(),
                  inserted.end());
    rich.runs = detail::compress(styles, base);
    if (!pasted)
    {
        result.typing = draft_.typing;
    }

    if (!draft_.rich->paragraphs.empty() || pasted)
    {
        auto paragraphs = detail::paragraphs(*draft_.rich, before, base);
        const auto first = detail::paragraph(before, start);
        const auto last = detail::paragraph(before, end);
        const auto count = detail::paragraph(after.substr(start, added), added);
        const auto middle = pasted ? detail::paragraphs(*pasted->rich, pasted->value, pasted->style)
                                   : std::vector<paragraph_style>(count + 1, paragraphs[first]);
        auto at = paragraphs.erase(paragraphs.begin() + static_cast<std::ptrdiff_t>(first),
                                   paragraphs.begin() + static_cast<std::ptrdiff_t>(last + 1));
        paragraphs.insert(at, middle.begin(), middle.end());
        rich.paragraphs = std::move(paragraphs);
    }

    return result;
}

/// @brief A collapsed selection sets the pending typing style without changing history.
bool text_box::format(const text_box_style& style)
{
    if (!editable() || !draft_.rich || preedit_ || !valid_style(style))
    {
        return false;
    }

    auto appearance = style;
    appearance.alignment = options_.style.alignment;
    if (draft_.entry.selection().empty())
    {
        draft_.typing = appearance;
        return true;
    }

    auto next = draft_;
    auto styles = detail::expand(*draft_.rich, draft_.entry.value().size(), options_.style);
    std::fill_n(styles.begin() + static_cast<std::ptrdiff_t>(detail::selection_start(draft_.entry)),
                draft_.entry.selection().size(), &appearance);
    next.rich->runs = detail::compress(styles, options_.style);
    next.typing.reset();
    return publish(std::move(next));
}

/// @brief The exclusive end of a selection never formats the following paragraph.
bool text_box::format_paragraph(paragraph_style style)
{
    if (!editable() || !draft_.rich || preedit_ || !valid_paragraph(style))
    {
        return false;
    }

    auto next = draft_;
    const auto text = draft_.entry.value();
    auto& paragraphs = next.rich->paragraphs;
    paragraphs = detail::paragraphs(*draft_.rich, text, options_.style);
    const auto start = detail::selection_start(draft_.entry);
    const auto length = draft_.entry.selection().size();
    const auto last = detail::paragraph(text, start + (length ? length - 1 : 0));
    for (auto i = detail::paragraph(text, start); i <= last; ++i)
    {
        paragraphs[i] = style;
    }

    return publish(std::move(next));
}
} // namespace atlas::ui
