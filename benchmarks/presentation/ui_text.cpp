/** @file @brief Separate native shaping, mask deduplication, page pressure and quad ownership. */
#include "census.hpp"
#include <atlas/ui_text/paint.hpp>

namespace
{
using namespace atlas::ui_text;
using atlas::presentation::census;
using atlas::presentation::within_budget;

/// @brief Observe the returned layout independently from private native font heaps.
bool native_layout()
{
    if (!available())
    {
        return true;
    }

    std::cout << "repeat,glyphs,masks,coverage,calls,requested,peak,live,us\n";
    for (unsigned repeat = 0; repeat < 3; ++repeat)
    {
        census window;
        {
            const auto output = shape({.text = "Atlas UI 0123456789 Atlas UI 0123456789"});
            const auto counts = window.close();
            if (!output.has_value() || output.value_if()->glyphs.empty())
            {
                return false;
            }

            const auto& layout = *output.value_if();
            std::size_t bytes{};
            for (const auto& mask : layout.bitmaps)
            {
                bytes += mask.coverage.size();
            }

            std::cout << repeat << ',' << layout.glyphs.size() << ',' << layout.bitmaps.size()
                      << ',' << bytes << ',' << counts.calls << ',' << counts.requested << ','
                      << counts.peak << ',' << counts.live << ',' << window.elapsed << '\n';
        }
        if (!window.balanced())
        {
            return false;
        }
    }

    return true;
}

/// @brief A 14 by 14 mask and two gutter pixels occupy one sixteenth of a 64 by 64 page.
bool pack_labels(bool distinct, std::size_t limit)
{
    std::array<text_layout, 64> labels{};
    std::uint8_t alpha = 1;
    for (auto& label : labels)
    {
        label.bitmaps.push_back({14, 14, std::vector<std::uint8_t>(196, alpha)});
        label.glyphs.assign(16, {{0, 0, 14, 14}, 0});
        if (distinct)
        {
            ++alpha;
        }
    }

    const auto expected = distinct ? 4U : 1U;
    census pack;
    auto output = glyph_atlas::pack(labels, {64, limit});
    const auto storage = pack.close();
    std::cout << distinct << ',' << limit << ',' << storage.calls << ',' << storage.requested << ','
              << storage.peak << ',' << storage.live << ',' << pack.elapsed;
    if (limit < expected)
    {
        std::cout << ",0,0,0\n";
        return output.error_if() && output.error_if()->code == text_errc::page_limit &&
               storage.peak && pack.balanced();
    }

    if (!output.has_value())
    {
        return false;
    }

    const auto& atlas = **output.value_if();
    const auto pages = atlas.pages().size();
    const auto page_bytes = pages * 64 * 64 * 4;
    if (pages != expected || storage.live < page_bytes ||
        !within_budget("packing", storage.peak, page_bytes + labels.size() * 16 * 72))
    {
        return false;
    }

    census geometry;
    {
        std::array<std::vector<atlas::ui::paint_quad>, 64> quads;
        for (std::size_t i = 0; i < labels.size(); ++i)
        {
            auto painted = glyph_quads(atlas, {.label = i, .origin = {}, .clip = {0, 0, 64, 64}});
            if (!painted.has_value() || painted.value_if()->size() != 16 ||
                painted.value_if()->front().texture != (distinct ? i / 16 + 1 : 1))
            {
                return false;
            }

            quads[i] = std::move(*painted.value_if());
        }

        const auto draws = geometry.close();
        if (!within_budget("glyph quads", draws.peak, labels.size() * 16 * 416))
        {
            return false;
        }

        std::cout << ',' << page_bytes << ',' << draws.live << ',' << draws.peak << '\n';
    }
    output.value_if()->reset();
    return geometry.balanced() && pack.balanced();
}
} // namespace

/// @brief Check atomic failure between two successful packs at different page counts.
int main()
{
    if (!native_layout())
    {
        return 1;
    }

    std::cout << "distinct,limit,calls,requested,peak,live,us,page_bytes,quads_live,quads_peak\n";
    return pack_labels(false, 1) && pack_labels(true, 3) && pack_labels(true, 4) ? 0 : 1;
}
