/** @file @brief Shared numeric admission without widgets, storage access or owner mutation. */
#include <algorithm>
#include <atlas/ui/virtual_range.hpp>
#include <cmath>
#include <stdexcept>

namespace atlas::ui
{
/// @brief Inspect only visible rows and preserve exact half-open source endpoints.
virtual_range visible_vertical_range(const item_source& source, float offset, float height,
                                     std::size_t overscan, std::size_t max_realized)
{
    if (!std::isfinite(offset) || offset < 0 || !std::isfinite(height) || height < 0 ||
        !std::isfinite(source.extent()) || source.extent() < 0 || !max_realized ||
        overscan > max_realized / 2)
    {
        throw std::invalid_argument("invalid virtual window or admission policy");
    }

    if (height == 0 || source.count() == 0)
    {
        return {};
    }

    auto first = source.locate(offset);
    if (first > source.count())
    {
        throw std::invalid_argument("invalid virtual source range");
    }

    auto last = first;
    while (last < source.count() && source.item(last).offset < static_cast<double>(offset) + height)
    {
        if (last - first >= max_realized)
        {
            throw std::overflow_error("visible virtual rows exceed admission limit");
        }

        ++last;
    }

    first -= std::min(first, overscan);
    last += std::min(source.count() - last, overscan);
    if (last - first > max_realized)
    {
        throw std::overflow_error("virtual rows plus overscan exceed admission limit");
    }

    return {first, last};
}
} // namespace atlas::ui
