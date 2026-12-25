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
std::optional<file_version> scan(const std::filesystem::path& path, std::uint64_t offset,
                                 std::span<std::uint8_t> output, std::stop_token cancellation,
                                 read_errc* failure = nullptr)
{
    std::error_code error;
    file_version version{std::filesystem::last_write_time(path, error)};
    if (error)
    {
        return std::nullopt;
    }

    std::ifstream file{path, std::ios::binary};
    if (!file)
    {
        return std::nullopt;
    }

    std::array<std::uint8_t, 16384> block;
    for (;;)
    {
        if (cancellation.stop_requested())
        {
            if (failure)
            {
                *failure = read_errc::cancelled;
            }

            return std::nullopt;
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
            return std::nullopt;
        }

        if (file.eof())
        {
            break;
        }
    }

    if (version.modified != std::filesystem::last_write_time(path, error) || error)
    {
        if (failure)
        {
            *failure = read_errc::source_changed;
        }

        return std::nullopt;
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
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error || !std::filesystem::is_regular_file(absolute, error))
    {
        return;
    }

    const auto version = scan(absolute, 0, {}, {});
    if (!version)
    {
        return;
    }

    state_ = std::make_shared<const impl>(absolute, *version);
    size_ = version->extent;
}

/// @brief Recheck the live input before installing a worker's prepared result.
bool file_snapshot::validate() const
{
    return valid() && scan(state_->path, 0, {}, {}) == state_->version;
}

/// @brief Release the private buffer if cancellation, I/O or version validation fails.
detail::acquisition
detail::snapshot_access::read(const file_snapshot& snapshot, const read_request& request,
                              const std::shared_ptr<buffer_reservation>& reservation,
                              std::stop_token cancellation, read_errc& code)
{
    if (!snapshot.valid())
    {
        return read_failure{read_errc::io_error};
    }

    if (!valid_range(snapshot.size(), request))
    {
        return read_failure{read_errc::out_of_range};
    }

    auto output = allocate_buffer(reservation, request.size);
    if (!output)
    {
        return read_failure{read_errc::out_of_memory};
    }

    code = read_errc::io_error;
    const auto version = scan(snapshot.state_->path, request.offset, *output, cancellation, &code);
    if (!version)
    {
        return read_failure{code};
    }

    if (*version != snapshot.state_->version)
    {
        return read_failure{read_errc::source_changed};
    }

    return output;
}
} // namespace atlas::streaming
