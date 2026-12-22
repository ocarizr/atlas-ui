/** @file @brief SDK-free reference check for loose-file mutations during exact-range reads. */
#include "file_snapshot.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <span>

namespace atlas::streaming
{
namespace
{
/// @brief The reference profile uses byte content because standard C++ exposes no file ID.
struct file_version
{
    std::filesystem::file_time_type modified; ///< Reject a new write even at equal content.
    std::uint64_t extent{};                   ///< Complete scanned extent.
    std::uint64_t fingerprint{14695981039346656037ULL};   ///< FNV-1a change detector.
    bool operator==(const file_version&) const = default; ///< Compare the registered version.
};

/// @brief Copy the requested interval from the very bytes used to validate the generation.
file_version scan(const std::filesystem::path& path, std::uint64_t offset,
                  std::span<std::uint8_t> output, std::stop_token cancellation,
                  read_errc* failure = nullptr)
{
    file_version version{std::filesystem::last_write_time(path)};
    std::ifstream file{path, std::ios::binary};
    if (!file)
    {
        throw std::runtime_error("Cannot open versioned asset source");
    }

    std::array<std::uint8_t, 16384> block;
    for (;;)
    {
        if (cancellation.stop_requested())
        {
            throw jobs::job_cancelled{};
        }

        file.read(reinterpret_cast<char*>(block.data()), block.size());
        const auto bytes = std::span{block}.first(static_cast<std::size_t>(file.gcount()));
        const auto end = version.extent + bytes.size();
        const auto first = std::max(offset, version.extent);
        const auto last = std::min(offset + output.size(), end);
        if (first < last)
        {
            std::ranges::copy(bytes.subspan(first - version.extent, last - first),
                              output.subspan(first - offset).begin());
        }

        for (const auto byte : bytes)
        {
            version.fingerprint = (version.fingerprint ^ byte) * 1099511628211ULL;
        }

        version.extent = end;
        if (file.bad() || (file.fail() && !file.eof()))
        {
            throw std::runtime_error("Cannot read versioned asset source");
        }

        if (file.eof())
        {
            break;
        }
    }

    if (version.modified != std::filesystem::last_write_time(path))
    {
        if (failure)
        {
            *failure = read_errc::source_changed;
        }

        throw source_changed{};
    }

    return version;
}
} // namespace

/// @brief The reference registration retains only a path and a bounded version record.
struct file_snapshot::impl
{
    std::filesystem::path path; ///< Original absolute path.
    file_version version;       ///< Expected content, timestamp and extent.
};

/// @brief Register the source before handing the prepared mount to consumers.
file_snapshot::file_snapshot(const std::filesystem::path& path)
{
    const auto absolute = std::filesystem::absolute(path);
    if (!std::filesystem::is_regular_file(absolute))
    {
        throw std::invalid_argument("Expected a regular file for an asset snapshot");
    }

    const auto version = scan(absolute, 0, {}, {});
    state_ = std::make_shared<const impl>(absolute, version);
    size_ = version.extent;
}

/// @brief Recheck the live input before installing a worker's prepared result.
void file_snapshot::validate() const
{
    if (scan(state_->path, 0, {}, {}) != state_->version)
    {
        throw source_changed{};
    }
}

/// @brief Release the private buffer if cancellation, I/O or version validation fails.
detail::acquisition
detail::snapshot_access::read(const file_snapshot& snapshot, const read_request& request,
                              const std::shared_ptr<buffer_reservation>& reservation,
                              std::stop_token cancellation, read_errc& code)
{
    validate_range(snapshot.size(), request, code);
    code = read_errc::out_of_memory;
    auto output = allocate_buffer(reservation, request.size);
    code = read_errc::io_error;
    if (scan(snapshot.state_->path, request.offset, *output, cancellation, &code) !=
        snapshot.state_->version)
    {
        code = read_errc::source_changed;
        throw source_changed{};
    }

    return output;
}
} // namespace atlas::streaming
