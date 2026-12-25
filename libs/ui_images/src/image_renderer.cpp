/** @file @brief Immutable frame image resolution with automatic last-use fence recording. */
#include "residency_state.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::ui_images
{
/// @brief Reject invalid budgets before any native resource is allocated.
image_renderer::image_renderer(renderer::resource_store& resources, renderer::pass_renderer& passes,
                               residency_limits limits,
                               std::shared_ptr<std::pmr::memory_resource> memory,
                               diagnostics::services destinations)
{
    if (!jobs::is_coordinator_thread() || limits.max_images == 0 || limits.max_images > 4096 ||
        limits.max_resident_bytes < 4 || limits.max_uploads_per_frame == 0 ||
        limits.max_uploads_per_frame > 4096)
    {
        return;
    }

    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    impl_ = std::make_unique<impl>(resources, passes, limits, std::move(memory),
                                   std::move(destinations));
}

/// @brief Handle retirement is nonblocking; native resources retain their last submitted fences.
image_renderer::~image_renderer()
{
    if (!impl_)
    {
        return;
    }

    if (impl_->owner != std::this_thread::get_id() || impl_->busy)
    {
        std::terminate();
    }

    impl_->busy = true;
}

namespace
{
/// @brief Guard against synchronous diagnostic reentry while touching residency state.
struct owner_scope
{
    bool& busy; ///< Owner flag.

    explicit owner_scope(bool& flag) : busy(flag)
    {
        busy = true;
    } ///< Begin operation.

    ~owner_scope()
    {
        busy = false;
    } ///< Release on every exit.
};
} // namespace

/// @brief An admitted fallback may still be waiting for its transfer fence.
bool image_renderer::valid() const noexcept
{
    return impl_ && impl_->fallback;
}

/// @brief Explicit collection never waits for pending uploads or frames.
bool image_renderer::collect()
{
    if (!valid() || !impl_->check())
    {
        return false;
    }

    const owner_scope guard{impl_->busy};
    return impl_->collect();
}

/// @brief The fallback is a real resident GPU texture.
bool image_renderer::ready()
{
    if (!valid() || !impl_->check())
    {
        return false;
    }

    const owner_scope guard{impl_->busy};
    return impl_->fallback->ready();
}

/// @brief Every successful submission records resource use before another frame can evict it.
ui_renderer::paint_result<renderer::completion_token>
image_renderer::submit(const frame_payload& frame, renderer::texture_handle target,
                       renderer::surface_extent extent, renderer::recording_executor* recorder)
{
    using response =
        ui_renderer::paint_result<renderer::completion_token>; ///< Accepted submission or cause.
    if (!valid() || !impl_->check())
    {
        return response::failure(ui_renderer::paint_errc::owner);
    }

    const owner_scope guard{impl_->busy};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.images.gpu.submit", "ui.cpu"}};
    const auto fallback = impl_->fallback->binding();
    if (!fallback.has_value() || !impl_->prepare(frame))
    {
        scope.fail();
        return response::failure(ui_renderer::paint_errc::upload);
    }

    std::pmr::vector<ui_renderer::texture_binding> bindings(0, impl_->memory.get());
    bindings.reserve(impl_->wanted.size());
    std::size_t drawn = 0;
    for (const auto key : impl_->wanted)
    {
        auto* entry = impl_->find(key);
        const bool resident = entry && entry->wanted && entry->view.owner != 0;
        if (resident)
        {
            ++drawn;
        }

        const auto view = resident ? entry->view : fallback.value_if()->view;
        bindings.push_back({key, view});
    }

    auto completion =
        impl_->painter->submit_quads(frame.geometry(), target, extent, bindings, recorder);
    if (!completion.has_value())
    {
        scope.fail();
        return completion;
    }

    for (auto& entry : impl_->entries)
    {
        if (entry.wanted && entry.view.owner != 0)
        {
            entry.last_use = *completion.value_if();
        }
    }

    impl_->stats.drawn_images = drawn;
    return completion;
}

/// @brief Accounting includes retiring owners until actual queue completion permits reclamation.
residency_statistics image_renderer::statistics() const
{
    if (!valid() || !impl_->check())
    {
        return {};
    }

    auto result = impl_->stats;
    result.images = impl_->entries.size();
    result.failed =
        static_cast<std::size_t>(std::count_if(impl_->entries.begin(), impl_->entries.end(),
                                               [](const auto& entry)
                                               {
                                                   return entry.failed;
                                               }));
    return result;
}
} // namespace atlas::ui_images
