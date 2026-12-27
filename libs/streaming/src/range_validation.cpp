/** @file
 * @brief Shared exact-range validation used before payload allocation and transfer.
 */
#include "asset_reader.hpp"
#include <stdexcept>

namespace atlas::streaming::detail
{
/// @brief Use subtraction so offset plus size cannot overflow.
bool valid_range(std::uint64_t length, const read_request& request) noexcept
{
    return request.offset <= length && request.size <= length - request.offset;
}
} // namespace atlas::streaming::detail
