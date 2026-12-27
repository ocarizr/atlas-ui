/**
 * @file
 * @brief Streamer-fed ready-job decoding without worker waits or direct storage access.
 */
#pragma once
#include <atlas/jobs/execution.hpp>
#include <atlas/renderer_content/images.hpp>
#include <optional>

namespace atlas::renderer_content
{
/// @brief Stage at which content preparation stopped.
enum class content_errc : std::uint8_t
{
    invalid_request,  ///< Moved or already consumed.
    wrong_thread,     ///< Requires a coordinator.
    unavailable,      ///< No image decoder installed.
    admission,        ///< Refused before storage was scheduled.
    delivery,         ///< Callback dispatch or execution failed.
    acquisition,      ///< Streamer failed to provide bytes.
    decode,           ///< Decoder or returned pixels failed validation.
    cancelled,        ///< Stop requested before consumption.
    empty_shader,     ///< Empty source, including BOM-only data.
    oversized_shader, ///< Exceeds the source budget.
    embedded_nul      ///< Shader contains a NUL byte.
};

/// @brief Preserve the original cause for the stage that failed.
struct content_error
{
    content_errc code;                                    ///< Terminal stage.
    std::optional<streaming::admission_errc> admission{}; ///< Streamer refusal.
    std::optional<streaming::read_errc> acquisition{};    ///< Storage failure.
    std::optional<decode_errc> decode{};                  ///< Codec failure.
    std::optional<streaming::read_outcome> delivery{};    ///< Failed dispatch or callback.
};

/// @brief Callback-owned result survives loader/request destruction while accepted work drains.
template <class T> struct content_result
{
    std::stop_source cancellation;        ///< Shared cooperative cancellation signal.
    std::optional<content_error> failure; ///< Terminal refusal or worker failure.
    T value{}; ///< Published before the streamer's completion ticket becomes ready.
};

/// @brief Move-only asynchronous request; destroying it neither waits nor cancels accepted work.
template <class T> class content_request
{
  public:
    content_request(std::shared_ptr<content_result<T>> state, streaming::read_ticket completion)
        : state_(std::move(state)), completion_(std::move(completion))
    {
    } ///< Retain result and callback-completion lifetime.

    bool valid() const noexcept
    {
        return static_cast<bool>(state_);
    } ///< Whether completion can still be consumed.

    bool ready() const
    {
        return valid() && (!completion_.valid() || completion_.ready());
    } ///< Nonblocking observation; a ready request may still have failed.

    /// @brief Poll acquisition and decode independently without joining the callback.
    [[nodiscard]] std::optional<streaming::read_outcome> outcome() const
    {
        return completion_.poll();
    }

    void cancel() noexcept
    {
        if (state_)
        {
            state_->cancellation.request_stop();
        }
    } ///< Request storage cancellation and cooperative decode cancellation.

    using response = result<T, content_error>; ///< Single-consumption payload or failure.

    /// @brief Consume once on a coordinator. A rejected worker wait leaves ownership intact.
    [[nodiscard]] response get()
    {
        if (!jobs::is_coordinator_thread())
        {
            return response::failure(content_error{content_errc::wrong_thread});
        }

        if (!state_)
        {
            return response::failure(content_error{content_errc::invalid_request});
        }

        auto state = std::move(state_);
        auto ticket = std::move(completion_);
        if (ticket.valid())
        {
            const auto outcome = ticket.wait();
            if (!outcome.delivered())
            {
                return response::failure(
                    content_error{.code = content_errc::delivery, .delivery = outcome});
            }

            if (state->cancellation.stop_requested())
            {
                return response::failure(content_error{content_errc::cancelled});
            }
        }

        if (state->failure)
        {
            return response::failure(*state->failure);
        }

        return response::success(std::move(state->value));
    }

  private:
    std::shared_ptr<content_result<T>> state_; ///< Worker-written until completion publication.
    streaming::read_ticket
        completion_; ///< Observes callback and dispatch errors as well as success.
};

using image_request = content_request<std::shared_ptr<const image_data>>; ///< Decoded image result.
using shader_request = content_request<std::string>; ///< Bounded in-memory HLSL source result.

/// @brief Stateless consumer orchestration; streamer and its application pool outlive accepted
/// work.
class content_loader
{
  public:
    content_loader(streaming::asset_streamer& streamer,
                   std::shared_ptr<const image_decoder> decoder,
                   std::shared_ptr<std::pmr::memory_resource> memory = {},
                   diagnostics::services destinations =
                       {}); ///< Borrow storage and retain reentrant decode/allocator services.
    image_request read_image(
        streaming::read_request request, const image_limits& limits = {},
        jobs::job_priority priority =
            jobs::job_priority::background); ///< Admit one bounded image decode on ready delivery.
    shader_request
    read_shader(streaming::read_request request,
                jobs::job_priority priority =
                    jobs::job_priority::background); ///< Read at most 1 MiB of trusted HLSL without
                                                     ///< resolving file includes.
  private:
    streaming::asset_streamer& streamer_; ///< Exclusive storage boundary, borrowed for admission.
    std::shared_ptr<const image_decoder> decoder_;      ///< Reentrant buffer-only decode strategy.
    std::shared_ptr<std::pmr::memory_resource> memory_; ///< Thread-safe shared output allocator.
    diagnostics::services destinations_; ///< Optional retained logging/capture endpoints.
};
} // namespace atlas::renderer_content
