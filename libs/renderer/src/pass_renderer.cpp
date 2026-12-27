/** @file @brief Pipeline admission, retirement and atomic frame submission. */
#include "pass_renderer_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::renderer
{
/// @brief Validate resource coordinator access before allocating the pipeline registry.
resource_result<std::unique_ptr<pass_renderer>>
pass_renderer::try_create(resource_store& resources, pass_limits limits) noexcept
{
    using creation = resource_result<std::unique_ptr<pass_renderer>>; ///< Owned pass coordinator.
    auto created = std::make_unique<pass_renderer>(resources, limits);
    if (!created->impl_)
    {
        return creation::failure(created->failure_);
    }

    return creation::success(std::move(created));
}

/// @brief Retain the selected resource store and its coordinator.
pass_renderer::pass_renderer(resource_store& resources, pass_limits limits)
{
    if (!resources.impl_)
    {
        failure_ = resources.failure_;
        return;
    }

    const auto access = resources.impl_->access();
    if (const auto* error = access.error_if())
    {
        failure_ = *error;
        return;
    }

    if (!limits.valid())
    {
        failure_ = resource_errc::invalid_description;
        return;
    }

    impl_ = std::make_unique<impl>(resources.impl_, limits);
    if (!impl_->identity || !impl_->backend)
    {
        impl_.reset();
    }
}

/// @brief Drain while all pipeline and resource metadata are still alive.
pass_renderer::~pass_renderer() = default;

/// @brief Reject coordinator reentry before collecting resources or requesting a native pipeline.
result<pipeline_handle, resource_errc>
pass_renderer::try_create_pipeline(const pipeline_description& description) noexcept
{
    using creation = result<pipeline_handle, resource_errc>; ///< Compiled pipeline identity.
    const auto access = try_access();
    if (const auto* error = access.error_if())
    {
        return creation::failure(*error);
    }

    if (!description.valid())
    {
        return creation::failure(resource_errc::invalid_description);
    }

    return build_pipeline(description);
}

/// @brief Publish a native pipeline only after capacity admission and shader validation.
resource_result<pipeline_handle>
pass_renderer::build_pipeline(const pipeline_description& description)
{
    diagnostics::operation_measurement scope{impl_->resources->destinations,
                                             {"pass.create_pipeline", "renderer.cpu"}};
    const auto collected = collect();
    if (const auto* error = collected.error_if())
    {
        scope.fail();
        return resource_result<pipeline_handle>::failure(*error);
    }

    const auto found =
        std::find_if(impl_->pipelines.begin(), impl_->pipelines.end(),
                     [](const auto& entry)
                     {
                         return !entry.allocation &&
                                entry.generation != std::numeric_limits<std::uint64_t>::max();
                     });
    if (found == impl_->pipelines.end())
    {
        scope.fail();
        return resource_result<pipeline_handle>::failure(resource_errc::capacity_exceeded);
    }

    auto allocation = impl_->backend->create(description);
    if (const auto* error = allocation.error_if())
    {
        scope.fail();
        return resource_result<pipeline_handle>::failure(*error);
    }

    found->depth = description.depth;
    found->color_format = description.color_format;
    found->coverage = description.program == shader_program::coverage;
    found->allocation = std::move(*allocation.value_if());
    found->last_use = 0;
    found->live = true;
    return resource_result<pipeline_handle>::success(pipeline_handle{
        impl_->identity, static_cast<std::uint32_t>(found - impl_->pipelines.begin()),
        found->generation});
}

/// @brief Reclaim only fence-completed pipeline slots and recording storage.
resource_result<void> pass_renderer::collect()
{
    impl::submission_guard transaction{*impl_};
    const auto observed = impl_->resources->backend->completed();
    if (const auto* error = observed.error_if())
    {
        return resource_result<void>::failure(*error);
    }

    const auto done = *observed.value_if();
    impl_->backend->collect(done);
    for (auto& entry : impl_->pipelines)
    {
        if (entry.allocation && !entry.live && entry.last_use <= done)
        {
            entry.allocation.reset();
            if (entry.generation != std::numeric_limits<std::uint64_t>::max())
            {
                ++entry.generation;
            }
        }
    }

    return resource_result<void>::success();
}

/// @brief Pin immutable parameters, fully resolve prospective state, join recording and commit.
result<completion_token, recording_errc> pass_renderer::impl::submit(const frame_plan& frame,
                                                                     recording_executor* executor,
                                                                     recording_options options)
{
    using submission =
        result<completion_token, recording_errc>; ///< Published fence or recording failure.
    std::vector<scheduled_resource> states;
    std::vector<std::uint32_t> descriptors;
    // Retain one immutable owner across callbacks, worker joins and metadata publication.
    // A reference could dangle when a callback replaces the caller's frame.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
    const auto snapshot = frame;
    auto resolved = resolve(snapshot, states, descriptors);
    if (!resolved.has_value())
    {
        return submission::failure(recording_errc::rejected_frame);
    }

    if (software && !options.allow_software_parallel)
    {
        options.max_batches = 1;
    }

    submission_guard transaction{*this};
    const auto observed = resources->backend->completed();
    if (!observed.has_value())
    {
        return submission::failure(recording_errc::backend_failed);
    }

    backend->collect(*observed.value_if());
    if (!backend->frame_available())
    {
        return submission::failure(recording_errc::capacity_exceeded);
    }

    const auto recorded =
        backend->submit(*resolved.value_if(), executor, options, resources->destinations);
    if (const auto* error = recorded.error_if())
    {
        return submission::failure(*error);
    }

    const auto fence = *recorded.value_if();
    for (std::size_t index = 0; index < states.size(); ++index)
    {
        if (!states[index].touched)
        {
            continue;
        }

        auto& entry = resources->entries[index];
        entry.last_use = fence;
        entry.state = states[index].state;
        entry.initialized = states[index].initialized;
        if (states[index].written)
        {
            entry.initialization = fence;
        }
    }

    for (const auto index : descriptors)
    {
        resources->descriptors[index].last_use = fence;
    }

    for (const auto& pass : snapshot.passes())
    {
        for (const auto& draw : pass.draws)
        {
            pipelines[draw.pipeline.index].last_use = fence;
        }
    }

    return submission::success(completion_token{resources->device->identity, fence});
}

/// @brief Share the coordinator and transaction guard with external pipeline owners.
resource_result<void> pass_renderer::try_access() const noexcept
{
    if (!impl_)
    {
        return resource_result<void>::failure(failure_);
    }

    return impl_->resources->access();
}

/// @brief Admit only live pipelines of this renderer and retain the last-use fence.
resource_result<void> pass_renderer::try_release(pipeline_handle pipeline) noexcept
{
    auto access = try_access();
    if (!access.has_value())
    {
        return access;
    }

    auto* entry = live_slot(impl_->pipelines, impl_->identity, pipeline);
    if (!entry)
    {
        return resource_result<void>::failure(resource_errc::invalid_handle);
    }

    entry->live = false;
    return resource_result<void>::success();
}

/// @brief Keep a failed native completion query distinct from successful collection.
resource_result<void> pass_renderer::try_collect() noexcept
{
    auto access = try_access();
    if (!access.has_value())
    {
        return access;
    }

    return collect();
}

/// @brief Match the coordinator-only legacy recording policy.
result<completion_token, recording_errc> pass_renderer::try_submit(const frame_plan& frame) noexcept
{
    return try_record(frame, nullptr, {4096, 1});
}

/// @brief Preserve explicit scheduler failures without publishing prospective GPU metadata.
result<completion_token, recording_errc>
pass_renderer::try_submit(const frame_plan& frame, recording_executor& executor,
                          recording_options options) noexcept
{
    return try_record(frame, &executor, options);
}

/// @brief Perform thread and bounds checks before entering native recording.
result<completion_token, recording_errc>
pass_renderer::try_record(const frame_plan& frame, recording_executor* executor,
                          recording_options options) noexcept
{
    using submission =
        result<completion_token, recording_errc>; ///< Published fence or recording failure.
    const auto access = try_access();
    if (const auto* error = access.error_if())
    {
        return submission::failure(*error == resource_errc::wrong_thread
                                       ? recording_errc::wrong_thread
                                       : recording_errc::recording);
    }

    if (!options.valid() || options.max_batches > impl_->limits.max_recording_batches)
    {
        return submission::failure(recording_errc::invalid_policy);
    }

    diagnostics::operation_measurement measurement{impl_->resources->destinations,
                                                   {"pass.submit", "renderer.cpu"}};
    auto outcome = impl_->submit(frame, executor, options);
    if (!outcome.has_value())
    {
        measurement.fail();
    }

    return outcome;
}

/// @brief Observe recording without entering native APIs from another thread.
resource_result<recording_statistics> pass_renderer::try_last_recording() const noexcept
{
    const auto access = try_access();
    if (const auto* error = access.error_if())
    {
        return resource_result<recording_statistics>::failure(*error);
    }

    return resource_result<recording_statistics>::success(impl_->backend->last_recording());
}

/// @brief GPU timings become available through collect after the submission fence completes.
resource_result<gpu_timing_statistics> pass_renderer::try_gpu_timing() const noexcept
{
    const auto access = try_access();
    if (const auto* error = access.error_if())
    {
        return resource_result<gpu_timing_statistics>::failure(*error);
    }

    return resource_result<gpu_timing_statistics>::success(impl_->backend->gpu_timing());
}
} // namespace atlas::renderer
