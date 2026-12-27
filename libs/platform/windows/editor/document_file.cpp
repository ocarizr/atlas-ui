/** @file @brief Windows editor file metadata and durable sibling-temp replacement. */
#include "document_file.hpp"
#include <Windows.h>
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>
#include <atlas/streaming/bootstrap.hpp>
#include <atomic>
#include <limits>
#include <optional>
#include <system_error>

namespace atlas::editor
{
/// @brief Keep user choices outside engine/submodule sources and project assets.
std::filesystem::path editor_preferences_path()
{
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (length == 0 || length > 32768)
    {
        return {};
    }

    std::wstring directory(length, L'\0');
    const auto copied = GetEnvironmentVariableW(L"LOCALAPPDATA", directory.data(), length);
    if (copied == 0 || copied >= length)
    {
        return {};
    }

    directory.resize(copied);
    return std::filesystem::path{directory} / "AtlasUI" / "editor.yaml";
}

namespace
{
/// @brief Probe metadata for streamer registration, distinguishing missing from inaccessible.
std::optional<std::uint64_t> file_length(const std::filesystem::path& path, bool& missing)
{
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info))
    {
        if (const auto error = GetLastError();
            error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        {
            missing = true;
            return std::nullopt;
        }

        return {};
    }

    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
    {
        return {};
    }

    return (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow;
}

/// @brief A uniquely created sibling file is removed unless its rename succeeds.
class pending_file
{
  public:
    /// @brief Reserve a temporary file without truncating a file owned by another process.
    explicit pending_file(const std::filesystem::path& destination)
    {
        static std::atomic<std::uint64_t> next{1};
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            path_ = destination;
            path_ += L".atlas-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                     std::to_wstring(next.fetch_add(1, std::memory_order_relaxed)) + L".tmp";
            handle_ = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE)
            {
                return;
            }

            if (GetLastError() != ERROR_FILE_EXISTS)
            {
                break;
            }
        }

        path_.clear();
    }

    /// @brief Close and remove only the candidate owned by this save.
    ~pending_file()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle_);
        }

        if (!path_.empty())
        {
            DeleteFileW(path_.c_str());
        }
    }

    pending_file(const pending_file&) = delete;            ///< Single native handle owner.
    pending_file& operator=(const pending_file&) = delete; ///< Single temporary path owner.

    /// @brief Flush complete XML before a same-directory atomic replacement.
    bool publish(std::string_view bytes, const std::filesystem::path& destination,
                 bool replace = true)
    {
        if (handle_ == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        DWORD written = 0;
        if (!WriteFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr))
        {
            return false;
        }

        if (written != bytes.size())
        {
            return false;
        }

        if (!FlushFileBuffers(handle_))
        {
            return false;
        }

        if (!CloseHandle(handle_))
        {
            return false;
        }

        handle_ = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(path_.c_str(), destination.c_str(),
                         (replace ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH))
        {
            return false;
        }

        path_.clear();
        return true;
    }

  private:
    std::filesystem::path path_;           ///< Exclusively created sibling.
    HANDLE handle_ = INVALID_HANDLE_VALUE; ///< Native write handle until publication.
};
} // namespace

/// @brief Resolve the real executable path independently of the working directory.
std::filesystem::path installed_tools_root()
{
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size())
    {
        return {};
    }

    path.resize(length);
    return std::filesystem::path{path}.parent_path() / "content" / "editor_tools";
}

/// @brief Missing files start a fresh editor document.
bool document_exists(const std::filesystem::path& path)
{
    bool missing = false;
    return file_length(path, missing).has_value();
}

/// @brief Register exactly the selected document, then delegate byte acquisition to the streamer.
std::string read_editor_source(const std::filesystem::path& path, jobs::job_system& jobs,
                               const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"editor.open", "editor"}};
    bool missing = false;
    const auto size = jobs::is_coordinator_thread() ? file_length(path, missing) : std::nullopt;
    if (!size || *size == 0 || *size > std::uint64_t{4} * 1024 * 1024)
    {
        scope.fail();
        return {};
    }

    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error)
    {
        scope.fail();
        return {};
    }

    streaming::asset_streamer storage{
        jobs, {{"source", streaming::loose_file_asset{absolute}}}, {}, {}, sinks};
    const auto acquired =
        streaming::read_for_setup(storage, {"source", 0, static_cast<std::size_t>(*size)});
    if (!acquired.has_value())
    {
        diagnostics::write(sinks, diagnostics::log_level::error, "storage",
                           "Could not read the registered document");
        scope.fail();
        return {};
    }

    const auto& bytes = *acquired.value_if();
    return {reinterpret_cast<const char*>(bytes->data()), bytes->size()};
}

/// @brief Parse authoring bytes with the source filename in validation errors.
std::optional<ui_content::document> open_document(const std::filesystem::path& path,
                                                  jobs::job_system& jobs,
                                                  const diagnostics::services& sinks)
{
    const auto bytes = read_editor_source(path, jobs, sinks);
    if (bytes.empty())
    {
        return {};
    }

    const auto name = path.filename().string();
    return ui_content::parse_xml({bytes, name}, sinks);
}

/// @brief Persist canonical authoring values without holding a preview or touching the engine tree.
bool save_document(const std::filesystem::path& path, const ui_content::document& source,
                   const diagnostics::services& sinks)
{
    diagnostics::operation_measurement scope{sinks, {"editor.save", "editor"}};
    const auto bytes = ui_content::write_xml(source, sinks);
    auto measured = !bytes.empty() && write_editor_source(path, bytes);
    if (!measured)
    {
        scope.fail();
    }

    return measured;
}

/// @brief The destination is replaced only after all acquired bytes are durable.
bool write_editor_source(const std::filesystem::path& path, std::string_view bytes, bool replace)
{
    if (bytes.size() > std::numeric_limits<DWORD>::max())
    {
        return false;
    }

    pending_file candidate{path};
    return candidate.publish(bytes, path, replace);
}

/// @brief Removal failure leaves the checkpoint available for retry.
bool remove_document(const std::filesystem::path& path)
{
    if (!DeleteFileW(path.c_str()))
    {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
        {
            return false;
        }
    }

    return true;
}

/// @brief The application worker pool outlives the returned workspace services.
document_storage make_document_storage(jobs::job_system& jobs, diagnostics::services sinks)
{
    return {[&jobs, sinks](const auto& path) -> std::optional<ui_content::document>
            {
                return open_document(path, jobs, sinks);
            },
            [sinks](const auto& path, const auto& source)
            {
                return save_document(path, source, sinks);
            },
            [](const auto& path)
            {
                return remove_document(path);
            },
            [](const std::filesystem::path& left, const std::filesystem::path& right)
            {
                std::error_code error;
                const auto a = std::filesystem::weakly_canonical(left, error).native();
                if (error)
                {
                    return false;
                }

                const auto b = std::filesystem::weakly_canonical(right, error).native();
                if (error)
                {
                    return false;
                }

                return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
            },
            [](const auto& path)
            {
                bool missing = false;
                if (file_length(path, missing))
                {
                    return std::optional{true};
                }

                return missing ? std::optional{false} : std::optional<bool>{};
            }};
}
} // namespace atlas::editor
