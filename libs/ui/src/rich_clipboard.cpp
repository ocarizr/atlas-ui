/** @file @brief Bounded Atlas clipboard records paired with ordinary Unicode text. */
#include "rich_text.hpp"
#include <iomanip>
#include <limits>
#include <sstream>

namespace atlas::ui
{
namespace
{
/// @brief Preserve float channels exactly across locale changes.
void write_style(std::ostream& out, const text_box_style& style)
{
    out << std::quoted(style.family) << ' ' << std::quoted(style.fallback) << ' ' << style.size
        << ' ' << style.weight << ' ' << style.italic << ' ' << style.underline << ' '
        << style.strike << ' ';
    for (auto channel : style.color)
    {
        out << channel << ' ';
    }
}

/// @brief All font names and numeric values are validated after decoding.
void read_style(std::istream& in, text_box_style& style)
{
    in >> std::quoted(style.family) >> std::quoted(style.fallback) >> style.size >> style.weight >>
        style.italic >> style.underline >> style.strike;
    for (auto& channel : style.color)
    {
        in >> channel;
    }
}

/// @brief Reject unknown versions, stale companions, unbounded counts and trailing data.
std::optional<text_box_options> decode(std::string_view text, const std::string& payload)
{
    if (payload.size() > input::formatted_clipboard_limit || text.empty() || text.size() > 4096 ||
        text.find('\r') != text.npos)
    {
        return {};
    }

    std::istringstream in{payload};
    in.imbue(std::locale::classic());
    std::string version;
    text_box_options options{.multiline = true};
    if (!(in >> version >> std::quoted(options.value)) || version != "Atlas1" ||
        options.value != text)
    {
        return {};
    }

    read_style(in, options.style);
    auto& rich = options.rich.emplace();
    std::size_t count = 0;
    if (!(in >> count) || count > text.size())
    {
        return {};
    }

    rich.runs.resize(count);
    for (auto& run : rich.runs)
    {
        in >> run.start >> run.length;
        read_style(in, run.style);
        if (!in)
        {
            return {};
        }
    }

    if (!(in >> count) || count != detail::paragraph(text, text.size()) + 1)
    {
        return {};
    }

    rich.paragraphs.resize(count);
    for (auto& paragraph : rich.paragraphs)
    {
        unsigned alignment = 0;
        if (!(in >> alignment >> paragraph.spacing) || alignment > 2)
        {
            return {};
        }

        paragraph.alignment = static_cast<paragraph_alignment>(alignment);
    }

    if (!(in >> std::ws).eof() || !valid_text_box(options))
    {
        return {};
    }

    return options;
}
} // namespace

/// @brief Clip and rebase every selected run and include both boundary paragraphs.
bool text_box::copy(const input::text_clipboard& clipboard) const
{
    const auto selected = draft_.entry.selection();
    if (selected.empty())
    {
        return false;
    }

    if (draft_.rich && clipboard.write_formatted)
    {
        const auto start = detail::selection_start(draft_.entry);
        const auto text = draft_.entry.value();
        const auto styles = detail::expand(*draft_.rich, text.size(), options_.style);
        const auto first = styles.begin() + static_cast<std::ptrdiff_t>(start);
        const auto runs = detail::compress(
            {first, first + static_cast<std::ptrdiff_t>(selected.size())}, options_.style);
        const auto paragraphs = detail::paragraphs(*draft_.rich, text, options_.style);
        const auto index = detail::paragraph(text, start);
        const auto count = detail::paragraph(selected, selected.size()) + 1;
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<float>::max_digits10) << "Atlas1 "
            << std::quoted(std::string(selected)) << ' ';
        write_style(out, options_.style);
        out << runs.size() << ' ';
        for (const auto& run : runs)
        {
            out << run.start << ' ' << run.length << ' ';
            write_style(out, run.style);
        }

        out << count << ' ';
        for (std::size_t i = index; i < index + count; ++i)
        {
            out << static_cast<unsigned>(paragraphs[i].alignment) << ' ' << paragraphs[i].spacing
                << ' ';
        }

        if (out && clipboard.write_formatted(selected, out.str()))
        {
            return true;
        }
    }

    return clipboard.write && clipboard.write(selected);
}

/// @brief Plain text remains authoritative even when the clipboard changes between reads.
bool text_box::paste(const input::text_clipboard& clipboard)
{
    const auto text = clipboard.read();
    if (!text)
    {
        return false;
    }

    auto next = draft_.entry;
    if (!next.replace_selection(*text))
    {
        return false;
    }

    if (draft_.rich && clipboard.read_formatted)
    {
        if (const auto data = clipboard.read_formatted())
        {
            if (const auto rich = decode(*text, *data))
            {
                return publish(replacement(std::move(next), &*rich));
            }
        }
    }

    return publish(replacement(std::move(next)));
}
} // namespace atlas::ui
