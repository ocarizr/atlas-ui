/** @file @brief Compile bounded semantic tables and publish compatible owner selections. */
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/ui/palette.hpp>
#include <cmath>
#include <limits>

namespace atlas::ui
{
/// @brief Restrict keys to portable, case-sensitive identifiers with bounded diagnostic storage.
bool valid_palette_key(std::string_view value) noexcept
{
    return !value.empty() && value.size() <= 64 &&
           std::ranges::all_of(value,
                               [](unsigned char c)
                               {
                                   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                          (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                                          c == '.';
                               });
}

namespace
{
/// @brief Sort once and validate every key and component before constructing an immutable palette.
bool prepare_colors(palette_definition& source)
{
    std::ranges::sort(source.colors, {}, &palette_color::key);
    std::string_view previous;
    for (const auto& entry : source.colors)
    {
        if (!valid_palette_key(entry.key) || entry.key == previous ||
            !std::ranges::all_of(entry.value,
                                 [](float v)
                                 {
                                     return std::isfinite(v) && v >= 0 && v <= 1;
                                 }))
        {
            return false;
        }

        previous = entry.key;
    }

    return true;
}
} // namespace

/// @brief Never expose an incomplete or malformed immutable palette.
std::shared_ptr<const palette> palette::try_compile(palette_definition source)
{
    if (!valid_palette_key(source.contract) || source.colors.empty() ||
        source.colors.size() > max_palette_colors || !prepare_colors(source))
    {
        return {};
    }

    return std::shared_ptr<const palette>{new palette{std::move(source)}};
}

/// @brief The private constructor receives only checked, sorted source data.
palette::palette(palette_definition source) : source_{std::move(source)}
{
}

/// @brief Resolve case-sensitive authoring names once, outside the warmed render path.
std::optional<palette_slot> palette::try_find(std::string_view key) const noexcept
{
    const auto found = std::ranges::lower_bound(source_.colors, key, {}, &palette_color::key);
    if (found == source_.colors.end() || found->key != key)
    {
        return std::nullopt;
    }

    return static_cast<palette_slot>(found - source_.colors.begin());
}

/// @brief A slot lookup cannot expose memory outside the immutable table.
const rgba* palette::try_color(palette_slot slot) const noexcept
{
    return slot < source_.colors.size() ? &source_.colors[slot].value : nullptr;
}

/// @brief Native construction and diagnostics share the exact sorted immutable definition.
const palette_definition& palette::definition() const noexcept
{
    return source_;
}

/// @brief No hash collision or nominal contract match can hide a changed key set.
bool palette::compatible(const palette& other) const noexcept
{
    return source_.contract == other.source_.contract &&
           std::ranges::equal(source_.colors, other.source_.colors, {}, &palette_color::key,
                              &palette_color::key);
}

/// @brief Context creation never accepts an uninitialized theme.
palette_context::palette_context(std::shared_ptr<const palette> initial,
                                 diagnostics::services sinks)
    : owner_{std::this_thread::get_id()}, selected_{std::move(initial)}, sinks_{std::move(sinks)}
{
    if (!selected_)
    {
        revision_ = 0;
    }
}

/// @brief Validate before a no-throw pointer publication; preserve the previous theme on failure.
bool palette_context::select(std::shared_ptr<const palette> candidate)
{
    if (owner_ != std::this_thread::get_id() || !selected_)
    {
        return false;
    }

    const diagnostics::operation_measurement scope{sinks_, {"ui.palette.select", "ui.content"}};
    if (!candidate || !selected_->compatible(*candidate))
    {
        diagnostics::write(sinks_, diagnostics::log_level::warning, "ui.palette",
                           "Rejected incompatible palette selection");
        return false;
    }

    if (candidate == selected_)
    {
        return true;
    }

    if (revision_ == std::numeric_limits<std::uint64_t>::max())
    {
        return false;
    }

    selected_ = std::move(candidate);
    ++revision_;
    return true;
}

/// @brief Workers retain immutable snapshots captured by their owner, never this context.
std::shared_ptr<const palette> palette_context::snapshot() const
{
    return owner_ == std::this_thread::get_id() ? selected_ : nullptr;
}

/// @brief Cheap frame-boundary change detection without comparing entire definitions.
std::uint64_t palette_context::revision() const
{
    return owner_ == std::this_thread::get_id() ? revision_ : 0;
}
} // namespace atlas::ui
