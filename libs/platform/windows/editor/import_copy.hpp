/** @file @brief Exclusive incremental editor writes and handle-based rollback. */
#pragma once
#include "asset_repository.hpp"
#include <Windows.h>
#include <atomic>
#include <cstring>

namespace atlas::editor
{
/// @brief Keep delete disposition on private bytes until the owner publishes a complete file.
class import_copy final : public staged_source
{
  public:
    /// @brief Create an exclusive temporary sibling marked for deletion on close.
    explicit import_copy(const std::filesystem::path& destination) : destination_{destination}
    {
        static std::atomic_uint64_t sequence{};
        const auto temporary = destination.parent_path() /
                               (L".atlas-import-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                std::to_wstring(sequence++) + L".tmp");
        file_ = CreateFileW(temporary.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ != INVALID_HANDLE_VALUE)
        {
            ready_ = discard(true);
        }
    }

    import_copy(const import_copy&) = delete; ///< Only one owner may publish or discard the file.
    import_copy&
    operator=(const import_copy&) = delete; ///< Keep handle ownership bound to this transaction.

    /// @brief Roll back an uncommitted rename before releasing the file handle.
    ~import_copy() override
    {
        if (file_ != INVALID_HANDLE_VALUE)
        {
            if (!committed_)
            {
                discard(true);
            }

            CloseHandle(file_);
        }
    }

    /// @brief No buffering or implicit retry of partial writes.
    bool append(std::span<const std::uint8_t> bytes) const
    {
        DWORD written{};
        return ready_ &&
               WriteFile(file_, bytes.data(), static_cast<DWORD>(bytes.size()), &written,
                         nullptr) &&
               written == bytes.size();
    }

    /// @brief Finish persistence off the editor thread.
    bool flush() const
    {
        return ready_ && FlushFileBuffers(file_);
    }

    /// @brief Rename the same open file without replacing an existing destination.
    bool publish(const std::filesystem::path& target) override
    {
        if (!ready_ || target != destination_ || target.native().size() > 32767)
        {
            return false;
        }

        const auto bytes = target.native().size() * sizeof(wchar_t);
        const auto size = sizeof(FILE_RENAME_INFO) + bytes;
        auto buffer = std::make_unique<std::byte[]>(size);
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.get());
        info->FileNameLength = static_cast<DWORD>(bytes);
        std::memcpy(info->FileName, target.c_str(), bytes);
        return discard(false) &&
               SetFileInformationByHandle(file_, FileRenameInfo, info, static_cast<DWORD>(size));
    }

    /// @brief Only the successful catalog commit transfers ownership.
    void commit() noexcept override
    {
        committed_ = true;
    }

  private:
    /// @brief Set or clear delete disposition on the owned file.
    bool discard(bool remove) const
    {
        FILE_DISPOSITION_INFO disposition{static_cast<BOOLEAN>(remove)};
        return SetFileInformationByHandle(file_, FileDispositionInfo, &disposition,
                                          sizeof(disposition)) != FALSE;
    }

    std::filesystem::path destination_;  ///< Authorized final path checked again before rename.
    HANDLE file_ = INVALID_HANDLE_VALUE; ///< Exclusive handle retained across the rename.
    bool ready_{};                       ///< Creation and initial delete disposition succeeded.
    bool committed_{};                   ///< Catalog publication transferred ownership.
};
} // namespace atlas::editor
