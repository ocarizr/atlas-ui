/** @file @brief Typed palette acquisition and generation-checked owner publication. */
#include "storage.hpp"
#include <atlas/jobs/execution.hpp>
#include <atlas/ui_content/palette.hpp>

namespace atlas::ui_content
{
/// @brief Reuse bootstrap/staged acquisition and cancellation, never direct filesystem access.
std::optional<palette_asset> load_palette(assets::asset_ref source, const construction& options)
{
    if (source.type != assets::asset_type::palette || options.reads.cancellation.stop_requested() ||
        (!options.staged && !jobs::is_coordinator_thread()))
    {
        return std::nullopt;
    }

    const auto info = options.storage.try_describe(source);
    const auto meta = options.storage.try_metadata(source);
    if (!info.has_value() || !meta.has_value())
    {
        return {};
    }

    const auto stamp = meta.value_if()->stamp;
    const auto input = detail::acquire(*info.value_if(), max_palette_bytes, options);
    if (!input)
    {
        return {};
    }

    const auto& bytes = *input;
    auto value =
        bytes.starts_with("APAL")
            ? try_decode_palette(std::as_bytes(std::span{bytes}))
            : parse_palette_xml({bytes, assets::format_id(source.id)}, options.diagnostics);
    if (!value || !options.storage.accepts(stamp))
    {
        return std::nullopt;
    }

    return palette_asset{stamp, std::move(value)};
}

/// @brief A completed stale read cannot overwrite a theme selected from the current mount.
bool publish_palette(ui::palette_context& context, const palette_asset& candidate,
                     const streaming::catalog_streamer& storage)
{
    if (!candidate.value || !storage.accepts(candidate.stamp))
    {
        return false;
    }

    return context.select(candidate.value);
}
} // namespace atlas::ui_content
