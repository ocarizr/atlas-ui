/** @file @brief Decode ready streamer buffers on its existing jobs and publish owned results. */
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <atlas/renderer_content/loader.hpp>

namespace atlas::renderer_content
{
namespace
{
/// @brief Keep refusals immediately consumable without waiting on a nonexistent callback.
template <class T>
content_request<T> rejected(std::shared_ptr<content_result<T>> state, content_error failure,
                            diagnostics::operation_measurement& scope)
{
    scope.fail();
    state->failure = failure;
    return {std::move(state), {}};
}

/// @brief Never access worker state after successful publication until the ticket signals.
template <class T, class Prepare>
content_request<T> submit(streaming::asset_streamer& streamer, streaming::read_request request,
                          jobs::job_priority priority, std::shared_ptr<content_result<T>> state,
                          diagnostics::operation_measurement& scope,
                          diagnostics::services destinations, diagnostics::operation_label label,
                          Prepare prepare)
{
    const auto stop = state->cancellation.get_token();
    auto admitted = streamer.try_read(
        std::move(request),
        [state, stop, destinations = std::move(destinations), label,
         prepare = std::move(prepare)](streaming::read_result result)
        {
            diagnostics::operation_measurement work{destinations, label};
            if (const auto* error = std::get_if<streaming::read_failure>(&result))
            {
                state->failure =
                    content_error{.code = error->code == streaming::read_errc::cancelled
                                              ? content_errc::cancelled
                                              : content_errc::acquisition,
                                  .acquisition = error->code};
            }
            else if (!stop.stop_requested())
            {
                prepare(*state,
                        **std::get_if<std::shared_ptr<const streaming::asset_bytes>>(&result),
                        stop);
            }

            if (stop.stop_requested() || state->failure)
            {
                work.fail();
            }
        },
        {priority, stop});
    if (const auto* error = admitted.error_if())
    {
        return rejected(std::move(state),
                        content_error{.code = content_errc::admission, .admission = *error}, scope);
    }

    return {std::move(state), std::move(*admitted.value_if())};
}

using image_state = content_result<std::shared_ptr<const image_data>>; ///< Worker-owned image slot.

/// @brief Check the codec contract before publishing any returned pixels.
void decode_image(image_state& state, const streaming::asset_bytes& bytes,
                  const std::stop_token& stop, const image_decoder& decoder,
                  const image_limits& limits,
                  const std::shared_ptr<std::pmr::memory_resource>& memory)
{
    auto decoded = decoder.decode(bytes, limits, memory, stop);
    if (const auto* error = decoded.error_if())
    {
        state.failure =
            content_error{.code = *error == decode_errc::cancelled ? content_errc::cancelled
                                                                   : content_errc::decode,
                          .decode = *error};
        return;
    }

    auto& image = *decoded.value_if();
    if (!image || !image->try_validate(limits).has_value())
    {
        state.failure =
            content_error{.code = content_errc::decode, .decode = decode_errc::invalid_output};
        return;
    }

    state.value = std::move(image);
}

/// @brief Strip a leading UTF-8 BOM and reject empty or embedded-NUL source.
void prepare_shader(content_result<std::string>& state, const streaming::asset_bytes& bytes,
                    const std::stop_token&)
{
    if (std::find(bytes.begin(), bytes.end(), 0) != bytes.end())
    {
        state.failure = content_error{content_errc::embedded_nul};
        return;
    }

    state.value.assign(bytes.begin(), bytes.end());
    if (state.value.starts_with("\xEF\xBB\xBF"))
    {
        state.value.erase(0, 3);
    }

    if (state.value.empty())
    {
        state.failure = content_error{content_errc::empty_shader};
    }
}
} // namespace

/// @brief Copy dependencies into accepted callbacks rather than borrowing the loader facade.
content_loader::content_loader(streaming::asset_streamer& streamer,
                               std::shared_ptr<const image_decoder> decoder,
                               std::shared_ptr<std::pmr::memory_resource> memory,
                               diagnostics::services destinations)
    : streamer_(streamer), decoder_(std::move(decoder)), memory_(std::move(memory)),
      destinations_(std::move(destinations))
{
    diagnostics::write(destinations_, diagnostics::log_level::info, "renderer.content",
                       "Content loader initialized");
}

/// @brief Streamer ready delivery is already CPU work; never schedule a worker that waits for I/O.
image_request content_loader::read_image(streaming::read_request request,
                                         const image_limits& limits, jobs::job_priority priority)
{
    diagnostics::operation_measurement scope{destinations_,
                                             {"content.image.request", "content.cpu"}};
    auto state = std::make_shared<image_state>();
    if (!decoder_)
    {
        return rejected(std::move(state), {content_errc::unavailable}, scope);
    }

    if (!limits.try_validate().has_value())
    {
        return rejected(std::move(state),
                        {.code = content_errc::decode, .decode = decode_errc::invalid_limits},
                        scope);
    }

    return submit(streamer_, std::move(request), priority, std::move(state), scope, destinations_,
                  {"content.image.decode", "content.cpu"},
                  [decoder = decoder_, memory = memory_,
                   limits](image_state& target, const streaming::asset_bytes& bytes,
                           const std::stop_token& stop)
                  {
                      decode_image(target, bytes, stop, *decoder, limits, memory);
                  });
}

/// @brief Bounded source preparation runs in ready delivery; compilation belongs to the GPU owner.
shader_request content_loader::read_shader(streaming::read_request request,
                                           jobs::job_priority priority)
{
    diagnostics::operation_measurement scope{destinations_,
                                             {"content.shader.request", "content.cpu"}};
    auto state = std::make_shared<content_result<std::string>>();
    if (request.size == 0 || request.size > std::size_t{1024} * 1024)
    {
        return rejected(
            std::move(state),
            {request.size == 0 ? content_errc::empty_shader : content_errc::oversized_shader},
            scope);
    }

    return submit(streamer_, std::move(request), priority, std::move(state), scope, destinations_,
                  {"content.shader.prepare", "content.cpu"}, prepare_shader);
}
} // namespace atlas::renderer_content
