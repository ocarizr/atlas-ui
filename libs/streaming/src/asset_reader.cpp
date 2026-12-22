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
                            read_errc& code) noexcept
{
    try
    {
        auto file = open_file(source.path);
        validate_range(file->size(), request, code);
        code = read_errc::out_of_memory;
        auto output = allocate_buffer(reservation, request.size);
        code = read_errc::io_error;
        file->read(request.offset, *output);
        return output;
    }
    catch (...)
    {
        return std::current_exception();
    }
}
} // namespace atlas::streaming::detail
