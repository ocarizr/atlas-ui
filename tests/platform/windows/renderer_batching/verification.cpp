/** @file @brief Full-image equality and cancellation side effects gate every measured variant. */
#include "study.hpp"
#include <algorithm>

namespace atlas::renderer::benchmarks
{
/// @brief Compare completed pixels and prove pre-record cancellation submits no GPU work.
study_result<> study::verify(const prepared_geometry& input, scenario shape, UINT count,
                             std::vector<std::byte>& reference)
{
    const auto rendered = submit(input, shape, count);
    if (const auto* error = rendered.error_if())
    {
        return study_result<>::failure(*error);
    }

    auto captured = resources_->readback(target_, resource_state::render_target, 0);
    if (!captured.has_value())
    {
        return study_result<>::failure(study_errc::native_failure);
    }

    auto& pixels = *captured.value_if();
    if (pixels.size() < 4)
    {
        return study_result<>::failure(study_errc::native_failure);
    }

    if (reference.empty())
    {
        reference = pixels;
        if (std::ranges::equal(std::span{pixels}.first(4), std::span{pixels}.last(4)))
        {
            return study_result<>::failure(study_errc::no_paint);
        }
    }
    else if (pixels != reference)
    {
        return study_result<>::failure(study_errc::mismatch);
    }

    const auto before = submissions_;
    const auto issued = device_->next_fence;
    std::stop_source cancellation;
    cancellation.request_stop();
    const auto declined = submit(input, shape, count, cancellation.get_token());
    const auto* reason = declined.error_if();
    const bool rejected = reason && *reason == study_errc::cancelled;
    if (!rejected || submissions_ != before || device_->next_fence != issued)
    {
        return study_result<>::failure(study_errc::side_effect);
    }

    const auto confirmed = resources_->readback(target_, resource_state::render_target, 0);
    if (!confirmed.has_value() || *confirmed.value_if() != reference)
    {
        return study_result<>::failure(study_errc::side_effect);
    }

    return study_result<>::success();
}
} // namespace atlas::renderer::benchmarks
