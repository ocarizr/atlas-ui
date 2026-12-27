/** @file @brief Check file identity and mutation metadata on the handle used for acquisition. */
#include "iocp_api.hpp"
#include <algorithm>
#include <array>
#include <system_error>

namespace atlas::streaming
{
namespace
{
/// @brief Metadata from one file handle, independent of the path that named it.
struct file_version
{
    std::uint64_t volume{};             ///< Volume owning the file identifier.
    std::array<unsigned char, 16> id{}; ///< File identity within the volume.
    std::int64_t creation{};            ///< Distinguish recycled identifiers.
    std::int64_t modified{};            ///< Last content write.
    std::int64_t changed{};             ///< Includes metadata edits and timestamp restoration.
    std::uint64_t extent{};             ///< Exact size at capture.
    bool operator==(const file_version&) const = default; ///< Compare the entire version.
};

/// @brief Keep the object stable between validation and the final completion packet.
auto open_source(const std::filesystem::path& path)
{
    const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    return std::unique_ptr<void, decltype(&CloseHandle)>{
        file == INVALID_HANDLE_VALUE ? nullptr : file, &CloseHandle};
}

/// @brief Query the same disk object that will service all chunks of this read.
std::optional<file_version> version_of(HANDLE file)
{
    FILE_ID_INFO identity{};
    FILE_BASIC_INFO times{};
    LARGE_INTEGER length{};
    if (!GetFileInformationByHandleEx(file, FileIdInfo, &identity, sizeof(identity)) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof(times)) ||
        !GetFileSizeEx(file, &length))
    {
        return std::nullopt;
    }

    file_version result{identity.VolumeSerialNumber, {},
                        times.CreationTime.QuadPart, times.LastWriteTime.QuadPart,
                        times.ChangeTime.QuadPart,   static_cast<std::uint64_t>(length.QuadPart)};
    std::ranges::copy(identity.FileId.Identifier, result.id.begin());
    return result;
}
} // namespace

/// @brief Only registration metadata survives between reads.
struct file_snapshot::impl
{
    std::filesystem::path path; ///< Absolute path captured at registration.
    file_version version;       ///< Expected object, times and extent.
};

/// @brief Release the registration handle before returning to the authoring coordinator.
file_snapshot::file_snapshot(const std::filesystem::path& path)
{
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error)
    {
        return;
    }

    auto file = open_source(absolute);
    if (!file)
    {
        return;
    }

    const auto version = version_of(file.get());
    if (!version)
    {
        return;
    }

    state_ = std::make_shared<const impl>(absolute, *version);
    size_ = version->extent;
}

/// @brief Recheck the captured generation and release the temporary handle.
bool file_snapshot::validate() const
{
    const auto file = detail::snapshot_access::open(*this);
    return file.has_value() && CloseHandle(*file.value_if());
}

/// @brief Reject changed sources before allocating output or handing a request to the OS.
detail::handle_result detail::snapshot_access::open(const file_snapshot& snapshot)
{
    if (!snapshot.valid())
    {
        return handle_result::failure(read_failure{read_errc::io_error, ERROR_INVALID_HANDLE});
    }

    auto file = open_source(snapshot.state_->path);
    if (!file)
    {
        return handle_result::failure(read_failure{read_errc::io_error, GetLastError()});
    }

    const auto version = version_of(file.get());
    if (!version)
    {
        return handle_result::failure(read_failure{read_errc::io_error, GetLastError()});
    }

    if (*version != snapshot.state_->version)
    {
        return handle_result::failure(read_failure{read_errc::source_changed});
    }

    return handle_result::success(file.release());
}
} // namespace atlas::streaming
