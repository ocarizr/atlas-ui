/** @file @brief Bounded native I/O followed by ready-job hashing and typed content inspection. */
#include "asset_acquisition.hpp"
#include "asset_analysis.hpp"
#include <Windows.h>
#include <atlas/diagnostics/services.hpp>
#include <bcrypt.h>
#include <optional>

namespace atlas::editor
{
/// @brief The SHA-256 digest detects changed sources at equal byte lengths.
std::string asset_source_hash(std::span<const std::uint8_t> bytes)
{
    std::array<UCHAR, 32> digest{};
    // The Windows one-shot hashing ABI accepts a mutable pointer for read-only input.
    const auto status = BCryptHash(
        BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(bytes.data()),
        static_cast<ULONG>(bytes.size()), digest.data(), static_cast<ULONG>(digest.size()));
    if (status < 0)
    {
        return {};
    }

    constexpr std::string_view hex = "0123456789abcdef";
    std::string output;
    output.reserve(64);
    for (const auto value : digest)
    {
        output.push_back(hex[value >> 4]);
        output.push_back(hex[value & 15]);
    }

    return output;
}

namespace
{
/// @brief Ticket completion is the publication barrier for this mailbox.
struct prepared_source
{
    asset_payload payload; ///< No owner-thread objects or callbacks.
};

/// @brief Both the streamer and its result remain owned until cancellation has drained.
class source_read final : public asset_read
{
  public:
    /// @brief Inspect metadata on the coordinator, then leave I/O to the storage implementation.
    source_read(const std::filesystem::path& path, assets::asset_type type, jobs::job_system& jobs,
                const diagnostics::services& sinks)
        : source_{path}
    {
        const auto size = source_.size();
        if (!source_.valid() || !size || size > std::uint64_t{16} * 1024 * 1024)
        {
            return;
        }

        streaming::streamer_limits limits;
        limits.max_read_bytes = std::size_t{16} * 1024 * 1024;
        reader_ = std::make_unique<streaming::asset_streamer>(
            jobs, streaming::asset_catalog{{"source", source_}}, limits, nullptr, sinks);
        ticket_ = reader_->read(
            {"source", 0, static_cast<std::size_t>(size)},
            [output = output_, type, token = stop_.get_token(),
             sinks](streaming::read_result result)
            {
                diagnostics::operation_measurement scope{
                    sinks, {"editor.assets.inspect", "editor.assets"}};
                if (std::holds_alternative<streaming::read_failure>(result))
                {
                    output->payload.issue = inspection_issue::acquisition_failed;
                    scope.fail();
                    return;
                }

                if (token.stop_requested())
                {
                    output->payload.issue = inspection_issue::acquisition_failed;
                    scope.fail();
                    return;
                }

                auto bytes =
                    std::get<std::shared_ptr<const streaming::asset_bytes>>(std::move(result));
                auto dependencies = inspect_asset(type, *bytes);
                if (!dependencies)
                {
                    if (type == assets::asset_type::view_model)
                    {
                        output->payload.issue = inspection_issue::invalid_view_model;
                    }
                    else
                    {
                        output->payload.issue = assets::is_ui(type)
                                                    ? inspection_issue::presentation_mismatch
                                                : type == assets::asset_type::localization
                                                    ? inspection_issue::invalid_localization
                                                    : inspection_issue::invalid_content;
                    }

                    scope.fail();
                    return;
                }

                output->payload = {bytes, std::move(*dependencies), asset_source_hash(*bytes)};
                if (token.stop_requested())
                {
                    output->payload.issue = inspection_issue::acquisition_failed;
                    scope.fail();
                    return;
                }
            },
            {.priority = jobs::job_priority::background, .cancellation = stop_.get_token()});
    }

    ~source_read() override
    {
        stop_.request_stop();
        if (reader_)
        {
            reader_->shutdown();
        }
    } ///< Reader joins delivery before mailbox and cancellation state retire.

    bool ready() const override
    {
        return !reader_ || ticket_.ready();
    } ///< Never wait on the editor owner during polling.

    asset_payload take() override
    {
        if (!reader_)
        {
            asset_payload failed{};
            failed.issue = inspection_issue::acquisition_failed;
            return failed;
        }

        const auto outcome = ticket_.get();
        if (!outcome.delivered())
        {
            asset_payload failed{};
            failed.issue = inspection_issue::acquisition_failed;
            return failed;
        }

        if (output_->payload.issue == inspection_issue::acquisition_failed)
        {
            return std::move(output_->payload);
        }

        if (!verify_source())
        {
            output_->payload.issue = inspection_issue::source_changed;
        }

        return std::move(output_->payload);
    } ///< Propagate ready-job failure without publishing partial metadata.

    bool verify_source() const override
    {
        return source_.validate();
    } ///< Check the snapshot again after owner-side byte validation.

    void cancel() noexcept override
    {
        stop_.request_stop();
    } ///< Real I/O cancellation through the streamer.
  private:
    streaming::file_snapshot source_; ///< Rechecked on the owner before publishing prepared bytes.
    std::stop_source stop_;           ///< Shared with I/O and CPU inspection.
    std::shared_ptr<prepared_source> output_ = std::make_shared<prepared_source>(); ///< Mailbox.
    std::unique_ptr<streaming::asset_streamer> reader_; ///< Persistent I/O for one accepted input.
    streaming::read_ticket ticket_; ///< Release/acquire synchronization for prepared bytes.
};
} // namespace

/// @brief The returned owner contains all asynchronous state and no repository pointer.
std::unique_ptr<asset_read> acquire_editor_asset(const std::filesystem::path& path,
                                                 assets::asset_type type, jobs::job_system& jobs,
                                                 const diagnostics::services& sinks)
{
    return std::make_unique<source_read>(path, type, jobs, sinks);
}
} // namespace atlas::editor
