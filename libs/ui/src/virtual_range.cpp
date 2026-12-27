/** @file @brief Shared numeric admission without widgets, storage access or owner mutation. */
#include <algorithm>
#include <atlas/ui/virtual_range.hpp>
#include <cmath>

namespace atlas::ui
{
/// @brief Inspect only visible rows and preserve exact half-open source endpoints.
virtual_range visible_vertical_range(const item_source& source, float offset, float height,
                                     std::size_t overscan, std::size_t max_realized)
{
    if (!source.valid() || !std::isfinite(offset) || offset < 0 || !std::isfinite(height) ||
        height < 0 || !std::isfinite(source.extent()) || source.extent() < 0 || !max_realized ||
        overscan > max_realized / 2)
    {
        return {0, 0, {frame_errc::invalid_request}};
    }

    if (height == 0 || source.count() == 0)
    {
        return {};
    }

    auto first = source.locate(offset);
    if (first > source.count())
    {
        return {0, 0, {frame_errc::invalid_request}};
    }

    auto last = first;
    while (last < source.count() && source.item(last).offset < static_cast<double>(offset) + height)
    {
        if (last - first >= max_realized)
        {
            return {0, 0, {frame_errc::capacity_exceeded}};
        }

        ++last;
    }

    first -= std::min(first, overscan);
    last += std::min(source.count() - last, overscan);
    if (last - first > max_realized)
    {
        return {0, 0, {frame_errc::capacity_exceeded}};
    }

    return {first, last};
}
} // namespace atlas::ui
