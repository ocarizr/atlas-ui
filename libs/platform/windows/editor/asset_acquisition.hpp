/** @file @brief Streamer-delivered CPU preparation with independently retained callback state. */
#pragma once
#include "asset_repository.hpp"
#include <algorithm>

namespace atlas::editor
{
/// @brief Exact ranges with no offset addition until delivery has been checked.
struct import_cursor
{
    std::uint64_t extent;   ///< Captured snapshot length.
    std::uint64_t offset{}; ///< End of the accepted prefix.

    /// @brief Subtract first so even the last range cannot overflow.
    streaming::read_request next(std::size_t limit) const
    {
        const auto remaining = offset < extent ? extent - offset : 0;
        return {"source", offset,
                static_cast<std::size_t>(std::min<std::uint64_t>(remaining, limit))};
    }

    /// @brief Short, empty and out-of-bounds deliveries never advance the prefix.
    bool advance(std::size_t expected, std::size_t actual)
    {
        if (!actual || actual != expected || offset >= extent || actual > extent - offset)
        {
            return false;
        }

        offset += actual;
        return true;
    }
};

/// @brief Hash acquired bytes using the system SHA-256 provider.
std::string asset_source_hash(std::span<const std::uint8_t> bytes);
/// @brief Return a cancelable acquisition whose callback captures no editor object.
std::unique_ptr<asset_read> acquire_editor_asset(const std::filesystem::path& path,
                                                 assets::asset_type type, jobs::job_system& jobs,
                                                 const diagnostics::services& sinks,
                                                 import_limits limits = {},
                                                 std::filesystem::path destination = {},
                                                 bool retain = false);
} // namespace atlas::editor
