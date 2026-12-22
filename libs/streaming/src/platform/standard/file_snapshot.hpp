/** @file @brief SDK-free access to a registered loose-file version. */
#pragma once
#include "asset_reader.hpp"

namespace atlas::streaming::detail
{
/// @brief SDK-free reference validation and range acquisition from the same byte stream.
struct snapshot_access
{
    /// @brief Validate the complete generation before publishing a requested range.
    static acquisition read(const file_snapshot& snapshot, const read_request& request,
                            const std::shared_ptr<buffer_reservation>& reservation,
                            std::stop_token cancellation, read_errc& code);
};
} // namespace atlas::streaming::detail
