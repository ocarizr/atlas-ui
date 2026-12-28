/** @file @brief Ordered range hashing on ready jobs with a dedicated persistence coordinator. */
#include "asset_acquisition.hpp"
#include "asset_analysis.hpp"
#include "import_copy.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/memory/runtime_resource.hpp>
#include <bcrypt.h>
#include <chrono>
#include <threads.h>

namespace atlas::editor
{
namespace
{
/// @brief One SHA-256 state per source, updated in logical offset order.
class fingerprint
{
  public:
    fingerprint()
    {
        BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0);
    }

    ~fingerprint()
    {
        if (hash_)
        {
            BCryptDestroyHash(hash_);
        }
    }

    fingerprint(const fingerprint&) = delete;
    fingerprint& operator=(const fingerprint&) = delete;

    /// @brief BCrypt's input is read-only despite the mutable ABI.
    bool append(std::span<const std::uint8_t> bytes)
    {
        return hash_ && bytes.size() <= MAXDWORD &&
               BCryptHashData(hash_, const_cast<PUCHAR>(bytes.data()),
                              static_cast<ULONG>(bytes.size()), 0) >= 0;
    }

    std::string finish()
    {
        std::array<UCHAR, 32> digest{};
        if (!hash_ ||
            BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0)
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

  private:
    BCRYPT_HASH_HANDLE hash_{};
};

/// @brief Raw media, scripts and unvalidated shader bytes need no whole-document parser.
bool document_input(assets::asset_type type)
{
    return assets::is_ui(type) || type == assets::asset_type::material ||
           type == assets::asset_type::view_model || type == assets::asset_type::flow ||
           type == assets::asset_type::localization || type == assets::asset_type::palette;
}

/// @brief Retain only bounded documents for typed inspection and owner validation.
inspection_issue inspect(asset_payload& output, assets::asset_type type)
{
    auto dependencies = inspect_asset(type, *output.bytes);
    if (dependencies)
    {
        output.dependencies = std::move(*dependencies);
        return inspection_issue::none;
    }
    if (type == assets::asset_type::view_model)
    {
        return inspection_issue::invalid_view_model;
    }
    if (type == assets::asset_type::localization)
    {
        return inspection_issue::invalid_localization;
    }
    return assets::is_ui(type) ? inspection_issue::presentation_mismatch
                               : inspection_issue::invalid_content;
}

/// @brief One coordinator owns the streamer. Only it waits for delivery and writes output.
class source_read final : public asset_read
{
    using clock = std::chrono::steady_clock;

  public:
    source_read(const std::filesystem::path& path, assets::asset_type type, jobs::job_system& jobs,
                const diagnostics::services& sinks, import_limits limits,
                std::filesystem::path destination, bool retain)
        : source_{path}, type_{type}, jobs_{jobs}, sinks_{sinks}, limits_{limits},
          destination_{std::move(destination)}, document_{retain || document_input(type)}
    {
        started_ = thrd_create(
                       &thread_,
                       [](void* state)
                       {
                           auto& self = *static_cast<source_read*>(state);
                           self.output_.issue = self.run();
                           self.seconds_ =
                               std::chrono::duration<double>(clock::now() - self.start_).count();
                           self.done_.store(true);
                           return 0;
                       },
                       this) == thrd_success;
        if (!started_)
        {
            output_.issue = inspection_issue::acquisition_failed;
            done_.store(true);
        }
    }

    ~source_read() override
    {
        cancel();
        if (started_)
        {
            thrd_join(thread_, nullptr);
        }
    }

    bool ready() const override
    {
        return done_.load();
    }

    void cancel() noexcept override
    {
        stop_.request_stop();
    }

    bool verify_source() const override
    {
        return source_.validate();
    }

    import_progress progress() const override
    {
        const auto seconds =
            ready() ? seconds_ : std::chrono::duration<double>(clock::now() - start_).count();
        return {completed_.load(), source_.size(), peak_.load(),
                memory_->statistics().allocation_calls, seconds};
    }

    asset_payload take() override
    {
        if (output_.issue == inspection_issue::none && !verify_source())
        {
            output_.issue = inspection_issue::source_changed;
        }
        return std::move(output_);
    }

  private:
    inspection_issue run()
    {
        constexpr std::size_t parser_limit = std::size_t{16} * 1024 * 1024;
        const auto size = source_.size();
        if (!source_.valid() || !size)
        {
            return inspection_issue::acquisition_failed;
        }
        if (document_ && size > parser_limit)
        {
            return inspection_issue::invalid_content;
        }
        const auto chunk =
            document_
                ? static_cast<std::size_t>(size)
                : std::min({limits_.chunk_bytes, limits_.buffer_bytes, std::size_t{MAXDWORD}});
        if (!chunk || chunk > limits_.buffer_bytes)
        {
            return inspection_issue::budget_exhausted;
        }

        streaming::streamer_limits policy;
        policy.max_read_bytes = chunk;
        policy.max_resident_bytes = limits_.buffer_bytes;
        policy.max_pending_requests = 1;
        policy.max_io_requests = 1;
        streaming::asset_streamer reader{jobs_, {{"source", source_}}, policy, memory_, sinks_};
        if (!reader.valid())
        {
            return inspection_issue::acquisition_failed;
        }
        fingerprint hash;
        auto copy = destination_.empty() ? nullptr : std::make_shared<import_copy>(destination_);
        import_cursor cursor{size};
        while (cursor.offset < size)
        {
            if (stop_.stop_requested())
            {
                return inspection_issue::acquisition_failed;
            }
            const auto issue = acquire(reader, hash, cursor, cursor.next(chunk));
            peak_ = reader.statistics().peak_resident_bytes;
            if (issue != inspection_issue::none)
            {
                return issue;
            }
            if (copy && !copy->append(*output_.bytes))
            {
                return inspection_issue::write_failed;
            }
            if (!document_)
            {
                output_.bytes.reset();
            }
            completed_ = cursor.offset;
        }
        if (copy && !copy->flush())
        {
            return inspection_issue::write_failed;
        }
        output_.digest = hash.finish();
        if (output_.digest.empty() || stop_.stop_requested())
        {
            return inspection_issue::acquisition_failed;
        }
        output_.streamed_size = size;
        output_.staged = std::move(copy);
        return inspection_issue::none;
    }

    /// @brief The ticket synchronizes each callback before the next update or coordinator write.
    inspection_issue acquire(streaming::asset_streamer& reader, fingerprint& hash,
                             import_cursor& cursor, streaming::read_request range)
    {
        auto issue = inspection_issue::acquisition_failed;
        const auto count = range.size;
        auto ticket = reader.read(
            std::move(range),
            [this, count, &hash, &issue, &cursor](streaming::read_result result)
            {
                diagnostics::operation_measurement scope{
                    sinks_, {"editor.assets.inspect", "editor.assets"}};
                if (const auto* failure = std::get_if<streaming::read_failure>(&result))
                {
                    if (failure->code == streaming::read_errc::source_changed)
                    {
                        issue = inspection_issue::source_changed;
                    }
                    scope.fail();
                    return;
                }
                output_.bytes =
                    std::get<std::shared_ptr<const streaming::asset_bytes>>(std::move(result));
                if (!stop_.stop_requested() && output_.bytes &&
                    cursor.advance(count, output_.bytes->size()) && hash.append(*output_.bytes))
                {
                    issue = document_ ? inspect(output_, type_) : inspection_issue::none;
                }
                if (issue != inspection_issue::none)
                {
                    scope.fail();
                }
            },
            {.priority = jobs::job_priority::background, .cancellation = stop_.get_token()});
        return ticket.get().delivered() ? issue : inspection_issue::acquisition_failed;
    }

    streaming::file_snapshot source_;
    assets::asset_type type_;
    jobs::job_system& jobs_;
    diagnostics::services sinks_;
    import_limits limits_;
    std::filesystem::path destination_;
    bool document_;
    std::stop_source stop_;
    asset_payload output_;
    clock::time_point start_{clock::now()};
    double seconds_{};
    std::atomic_uint64_t completed_{};
    std::shared_ptr<memory::runtime_resource> memory_ =
        memory::make_runtime_resource({.collect_statistics = true});
    std::atomic_size_t peak_{};
    std::atomic_bool done_{};
    thrd_t thread_{};
    bool started_{};
};
} // namespace

std::string asset_source_hash(std::span<const std::uint8_t> bytes)
{
    fingerprint hash;
    return hash.append(bytes) ? hash.finish() : std::string{};
}

std::unique_ptr<asset_read> acquire_editor_asset(const std::filesystem::path& path,
                                                 assets::asset_type type, jobs::job_system& jobs,
                                                 const diagnostics::services& sinks,
                                                 import_limits limits,
                                                 std::filesystem::path destination, bool retain)
{
    return std::make_unique<source_read>(path, type, jobs, sinks, limits, std::move(destination),
                                         retain);
}
} // namespace atlas::editor
