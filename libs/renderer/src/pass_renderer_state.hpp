/** @file @brief Coordinator pipeline registry and transactional resource-state validation. */
#pragma once
#include "pass_backend.hpp"
#include "resource_store_state.hpp"
#include <atlas/diagnostics/instrumentation.hpp>

namespace atlas::renderer
{
/// @brief Pipeline metadata remains occupied until its last submission completes.
struct pipeline_entry
{
    std::shared_ptr<detail::gpu_pipeline> allocation; ///< Native immutable state.
    depth_mode depth =
        depth_mode::disabled; ///< Attachment compatibility without retaining shader source.
    texture_format color_format = texture_format::rgba8_unorm; ///< Required RTV format.
    bool coverage = false;        ///< Builtin that requires a linear R8 input.
    std::uint64_t generation = 1; ///< Nonwrapping slot lifetime.
    std::uint64_t last_use = 0;   ///< Protecting queue fence.
    bool live = false;            ///< Public identity validity.
};

/// @brief Prospective resource changes committed only after successful GPU submission.
struct scheduled_resource
{
    resource_state state; ///< State after all validated operations so far.
    bool initialized;     ///< Stored contents available to following operations.
    bool touched = false; ///< Extend the protecting fence when committed.
    bool written = false; ///< Publish a new initialization fence when committed.
};

/// @brief One pass renderer shares storage ownership but never creates a new device or scheduler.
class pass_renderer::impl
{
  public:
    impl(std::shared_ptr<resource_store::impl> store, pass_limits budgets)
        : resources(std::move(store)), limits(budgets),
          backend(detail::make_pass_backend(resources->backend, limits)),
          pipelines(resources->backend->memory())
    {
        pipelines.resize(limits.max_pipelines);
        software = resources->device->info().software;
        diagnostics::write(resources->destinations, diagnostics::log_level::info, "renderer.passes",
                           "Pass renderer initialized");
    } ///< Reserve the registry.

    ~impl()
    {
        if (active)
        {
            std::terminate();
        }

        const diagnostics::operation_scope scope{resources->destinations,
                                                 {"pass_renderer.shutdown", "renderer.cpu_wait"}};
        resources->backend->drain();
        diagnostics::write(resources->destinations, diagnostics::log_level::info, "renderer.passes",
                           "Pass renderer drained");
    } ///< Complete work before native state release.

    /// @brief Keep the resource transaction exclusively owned across callbacks and worker joins.
    struct submission_guard
    {
        explicit submission_guard(impl& owner) : owner_(owner)
        {
            owner_.resources->submitting = true;
            owner_.active = true;
        } ///< Begin non-reentrant recording.

        ~submission_guard()
        {
            owner_.resources->submitting = false;
            owner_.active = false;
        } ///< Release on success or failure.

        impl& owner_; ///< Coordinating renderer and its shared resource-store transaction.
    };

    pipeline_entry& get(pipeline_handle handle); ///< Check provenance, generation and coordinator.
    completion_token
    submit(const frame_plan& frame, recording_executor* executor,
           recording_options options); ///< Pin once, fully validate, join recording and commit.
    [[noreturn]] static void reject(frame_errc error); ///< Legacy submission diagnostic.
    result<detail::resolved_draw, frame_errc>
    resolve_draw(const draw_packet& draw, const detail::resolved_pass& pass,
                 std::vector<scheduled_resource>& states,
                 std::vector<std::uint32_t>&
                     descriptors); ///< Validate bindings and borrow the pinned packet.
    result<detail::resolved_pass, frame_errc>
    resolve_pass(const pass_description& pass, std::vector<scheduled_resource>& states,
                 std::vector<std::uint32_t>& descriptors); ///< Validate one ordered pass.
    result<std::vector<detail::resolved_pass>, frame_errc> resolve(
        const frame_plan& frame, std::vector<scheduled_resource>& states,
        std::vector<std::uint32_t>& descriptors); ///< Fully validate; results borrow frame storage.
    std::shared_ptr<resource_store::impl> resources; ///< Retain device and all resource registries.
    pass_limits limits;                              ///< Bounded admission policy.
    std::unique_ptr<detail::pass_backend> backend;   ///< Selected platform adapter.
    std::pmr::vector<pipeline_entry> pipelines;      ///< Includes fence-retired entries.
    std::uint64_t identity = detail::next_identity(); ///< Pipeline provenance.
    bool active = false;   ///< Destruction during this renderer's own submission is forbidden.
    bool software = false; ///< Immutable device capability cached outside frame submission.
};
} // namespace atlas::renderer
