/** @file @brief Validate explicit exact extents and build immutable numeric geometry only. */
#include "generation_plan.hpp"
#include <atlas/ui_mvvm/item_binding.hpp>
#include <cmath>

#include <algorithm>

namespace atlas::ui_content::detail
{
/// @brief Reject ambiguous geometry and resolve numeric metadata even for an empty source.
std::shared_ptr<generation_virtual_state>
make_generation_virtual(const mvvm::schema& schema, mvvm::collection_handle collection,
                        const generation_policy& policy, const generation_limits& limits)
{
    if (!policy.virtualization)
    {
        return {};
    }

    const auto& options = *policy.virtualization;
    if (!std::isfinite(options.height) || options.height < 0 ||
        !std::isfinite(options.empty_height) || options.empty_height < 0 ||
        (options.height > 0) == !options.height_field.empty() || options.height_field.size() > 64 ||
        options.overscan > limits.max_cells / 2 ||
        (policy.empty == empty_cell_policy::explicit_cells && options.height == 0 &&
         options.empty_height <= 0))
    {
        return {};
    }

    auto result = std::make_shared<generation_virtual_state>();
    if (!options.height_field.empty())
    {
        const auto field = schema.item_field(collection, options.height_field);
        const auto type = schema.item_type(field);
        if (type != mvvm::value_type::integer && type != mvvm::value_type::number)
        {
            return {};
        }

        result->height_field = field;
    }

    return result;
}

/// @brief Full record identity is independent from geometry-only one-based source indices.
std::optional<std::size_t> generation_position(const mvvm::collection_view& source,
                                               mvvm::item_handle item, std::size_t count)
{
    if (!generation_contains(source, item))
    {
        return {};
    }

    for (std::size_t i = 0; i < std::min(count, source.size()); ++i)
    {
        if (source.item(i) == item)
        {
            return i;
        }
    }

    return {};
}

namespace
{
/// @brief Never construct widgets or local models to obtain exact source extents.
std::shared_ptr<const ui::item_source>
geometry(const generation_candidate& candidate,
         const std::shared_ptr<std::pmr::memory_resource>& memory)
{
    const auto& state = *candidate.host.virtualized;
    if (!candidate.host.dirty->source && state.geometry)
    {
        return state.geometry;
    }

    if (!candidate.host.policy.virtualization)
    {
        return {};
    }

    const auto& options = *candidate.host.policy.virtualization;
    const auto empty_height = options.empty_height > 0 ? options.empty_height : options.height;
    if (!state.height_field &&
        (candidate.logical <= candidate.source.size() || empty_height == options.height))
    {
        return std::make_shared<ui::fixed_item_source>(
            ui::fixed_item_options{candidate.logical, options.height});
    }

    std::pmr::vector<ui::item_description> descriptions(0, memory.get());
    descriptions.reserve(candidate.logical);
    for (std::size_t i = 0; i < candidate.logical; ++i)
    {
        auto height = empty_height;
        if (i < candidate.source.size())
        {
            height = options.height;
            if (state.height_field)
            {
                const auto* value =
                    candidate.source.read(candidate.source.item(i), *state.height_field);
                if (!value)
                {
                    return {};
                }

                const auto converted = ui_mvvm::convert_property(*value, ui::property::height);
                if (!converted || !std::holds_alternative<float>(*converted))
                {
                    return {};
                }

                height = std::get<float>(*converted);
            }
        }

        if (!(height > 0))
        {
            return {};
        }

        descriptions.push_back({i + 1, height, 0});
    }

    return std::make_shared<ui::variable_item_source>(descriptions, memory);
}

/// @brief Preserve the first visible full identity, or its ordinal when that identity retired.
float anchored_offset(const generation_candidate& candidate, float position, float range)
{
    const auto& host = candidate.host;
    const auto& state = *host.virtualized;
    if (!state.geometry || state.geometry == candidate.geometry || !state.geometry->count() ||
        position != host.stats.offset)
    {
        return position;
    }

    const auto index =
        std::min(state.geometry->locate(host.stats.offset), state.geometry->count() - 1);
    std::optional<std::size_t> replacement;
    if (index < host.source.size())
    {
        replacement =
            generation_position(candidate.source, host.source.item(index), candidate.logical);
    }
    else if (index >= candidate.source.size() && index < candidate.logical)
    {
        replacement = index;
    }

    if (candidate.logical)
    {
        const auto next = replacement.value_or(std::min(index, candidate.logical - 1));
        position = candidate.geometry->item(next).offset +
                   (replacement ? host.stats.offset - state.geometry->item(index).offset : 0);
    }

    if (host.stats.offset > 0 &&
        host.stats.offset == std::max(0.f, state.geometry->extent() - state.height))
    {
        position = range;
    }

    return position;
}

/// @brief Navigation and source-removal fallback retain logical focus without forcing manual
/// reveal.
void focus(generation_candidate& candidate)
{
    const auto& navigation = *candidate.host.virtualized->navigation;
    const auto item = navigation.pending ? navigation.pending : navigation.focused;
    const auto available = std::min(candidate.logical, candidate.source.size());
    if (!item || !available)
    {
        return;
    }

    const auto found = generation_position(candidate.source, *item, available);
    candidate.focus_index = found.value_or(
        std::min(navigation.pending ? navigation.pending_index : navigation.index, available - 1));
    candidate.focused = candidate.source.item(candidate.focus_index);
}
} // namespace

/// @brief Compute a complete immutable geometry index and only a bounded realized range.
bool prepare_generation_window(generation_candidate& candidate, const ui::element_tree& tree,
                               const generation_limits& limits,
                               const std::shared_ptr<std::pmr::memory_resource>& memory)
{
    candidate.logical = generation_count(candidate.host, candidate.source);
    if (!candidate.host.virtualized)
    {
        candidate.range = {0, candidate.logical};
        return true;
    }

    const auto& state = *candidate.host.virtualized;
    if (!candidate.host.policy.virtualization)
    {
        return false;
    }

    const auto& options = *candidate.host.policy.virtualization;
    const auto panel = tree.panel(candidate.host.target);
    const auto* scroll = std::get_if<ui::scroll_layout>(&panel);
    if (!scroll || !scroll->vertical || scroll->horizontal)
    {
        return false;
    }

    candidate.geometry = geometry(candidate, memory);
    if (!candidate.geometry || !candidate.geometry->valid())
    {
        return false;
    }

    const auto height = state.requested_height;
    const auto range = std::max(0.f, candidate.geometry->extent() - height);
    auto position = anchored_offset(candidate, scroll->offset.y, range);
    focus(candidate);
    if (state.navigation->pending && candidate.focused)
    {
        const auto target = candidate.geometry->item(candidate.focus_index);
        if (candidate.focus_index == 0 || target.height > height || target.offset < position)
        {
            position = target.offset;
        }
        else if (target.offset + target.height > position + height)
        {
            position = target.offset + target.height - height;
        }
    }

    candidate.offset = std::clamp(position, 0.f, range);
    candidate.range = ui::visible_vertical_range(*candidate.geometry, candidate.offset, height,
                                                 options.overscan, limits.max_cells);
    return static_cast<bool>(candidate.range.status);
}
} // namespace atlas::ui_content::detail
