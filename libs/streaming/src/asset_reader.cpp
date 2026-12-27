/** @file
 * @brief Exact file-range acquisition through a platform-neutral storage handle.
 */
#include "asset_reader.hpp"
#include "file_reader.hpp"
#include <stdexcept>

namespace atlas::streaming::detail
{
/// @brief Return complete owned bytes or the original acquisition error, never a partial buffer.
acquisition read_file_asset(const loose_file_asset& source, const read_request& request,
                            const std::shared_ptr<buffer_reservation>& reservation,
                            read_errc&) noexcept
{
    auto file = open_file(source.path);
    if (!file)
    {
        return read_failure{read_errc::io_error};
    }

    if (!valid_range(file->size(), request))
    {
        return read_failure{read_errc::out_of_range};
    }

    auto output = allocate_buffer(reservation, request.size);
    if (!output)
    {
        return read_failure{read_errc::out_of_memory};
    }

    if (!file->read(request.offset, *output))
    {
        return read_failure{read_errc::io_error};
    }

    return output;
}
} // namespace atlas::streaming::detail
