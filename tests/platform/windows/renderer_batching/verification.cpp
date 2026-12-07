/** @file @brief Full-image equality and cancellation side effects gate every measured variant. */
#include "study.hpp"
#include <algorithm>

namespace atlas::renderer::benchmarks
{
/// @brief Compare completed pixels and prove pre-record cancellation submits no GPU work.
void study::verify(const prepared_geometry& input, scenario shape, UINT count,
                   std::vector<std::byte>& reference)
{
    submit(input, shape, count);
    auto pixels = resources_->readback(target_, resource_state::render_target, 0);
    if (reference.empty())
    {
        reference = pixels;
        if (std::ranges::equal(std::span{pixels}.first(4), std::span{pixels}.last(4)))
        {
            throw std::runtime_error("batching reference did not paint the first quad");
        }
    }
    else if (pixels != reference)
    {
        throw std::runtime_error(std::string{"batching pixel mismatch: "} + shape.name);
    }

    const auto before = submissions_;
    const auto issued = device_->next_fence;
    std::stop_source cancellation;
    cancellation.request_stop();
    bool rejected = false;
    try
    {
        submit(input, shape, count, cancellation.get_token());
    }
    catch (const std::runtime_error& error)
    {
        rejected = std::string_view{error.what()} == "batching study cancelled before recording";
    }

    if (!rejected || submissions_ != before || device_->next_fence != issued ||
        resources_->readback(target_, resource_state::render_target, 0) != reference)
    {
        throw std::runtime_error("cancelled batching study published GPU work or changed pixels");
    }
}
} // namespace atlas::renderer::benchmarks
