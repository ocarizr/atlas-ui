/** @file @brief Owner-thread layout lifecycle, cancellation and atomic live publication. */
#include "layout_state.hpp"
#include "preparation_limit.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>
#include <atlas/ui/element_tree.hpp>

namespace atlas::ui
{
namespace
{
/// @brief Root work is weighted by the engine's total dirty-node threshold before phase dispatch.
frame_limits phases(layout_limits limits)
{
    frame_limits result;
    result.max_items = limits.max_nodes;
    result.max_phases = 2;
    result.min_parallel_items = 1;
    result.grain = 1;
    result.max_chunks = limits.max_chunks;
    result.assignment = limits.assignment;
    return result;
}

/// @brief Keep the engine guarded while scopes, callbacks and publication unwind.
class layout_guard
{
  public:
    explicit layout_guard(bool& busy) : busy_(busy)
    {
        busy_ = true;
    } ///< Enter checked scope.

    ~layout_guard()
    {
        busy_ = false;
    } ///< Restore even after allocation/cancellation failure.

    layout_guard(const layout_guard&) = delete;            ///< One reset owner.
    layout_guard& operator=(const layout_guard&) = delete; ///< Never duplicate guards.
  private:
    bool& busy_; ///< Borrowed owner-only flag.
};
} // namespace

/// @brief The phase executor and all branch vectors retain the same allocation policy.
layout_engine::impl::impl(jobs::job_dispatcher client, layout_limits policy,
                          std::shared_ptr<std::pmr::memory_resource> resource,
                          diagnostics::services services)
    : dispatcher(std::move(client)), limits(policy), memory(std::move(resource)),
      destinations(std::move(services)), frames(dispatcher, phases(policy), memory, destinations),
      cache(0, memory.get())
{
}

/// @brief Affinity is checked before mutable cache or busy-state observations.
bool layout_engine::impl::check() const
{
    if (!jobs::is_coordinator_thread() || owner != std::this_thread::get_id() || busy)
    {
        return false;
    }

    return true;
}

/// @brief No scheduler, filesystem or graphics backend is created by layout.
layout_engine::layout_engine(jobs::job_dispatcher dispatcher, layout_limits limits,
                             std::shared_ptr<std::pmr::memory_resource> memory,
                             diagnostics::services destinations)
{
    if (!jobs::is_coordinator_thread() || limits.max_nodes == 0 || limits.max_nodes > 65536 ||
        limits.min_parallel_nodes == 0 || limits.max_chunks == 0 || limits.max_chunks > 64 ||
        limits.assignment > jobs::range_execution::single_task)
    {
        initialization_ = {jobs::is_coordinator_thread() ? frame_errc::invalid_request
                                                         : frame_errc::wrong_thread};
        return;
    }

    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        initialization_ = {frame_errc::storage_exhausted};
        return;
    }

    impl_ = std::make_unique<impl>(std::move(dispatcher), limits, std::move(memory),
                                   std::move(destinations));
    const layout_guard guard{impl_->busy};
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.layout",
                       "layout initialized");
}

/// @brief Keep the guard active during nested phase/cache destruction and resource callbacks.
layout_engine::~layout_engine()
{
    if (!impl_ || !impl_->check())
    {
        return;
    }

    impl_->busy = true;
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.layout",
                       "layout released");
}

/// @brief Immutable calculations may be retained independently from live publication.
layout_snapshot layout_engine::calculate(const element_snapshot& snapshot,
                                         const jobs::job_options& options)
{
    if (!impl_ || !impl_->check())
    {
        layout_snapshot rejected;
        rejected.status_ = impl_ ? frame_status{frame_errc::wrong_thread} : initialization_;
        return rejected;
    }

    const layout_guard guard{impl_->busy};
    impl_->stats = {};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.layout.calculate", "ui.cpu"}};
    layout_snapshot result{impl_->compute(snapshot, options)};
    result.status_ = impl_->stats.status;
    impl_->stats.failed = !result.status_;
    if (impl_->stats.failed)
    {
        scope.fail();
        diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "ui.layout",
                           "layout calculation failed");
    }

    return result;
}

/// @brief Requested viewport changes remain requested inputs if calculation fails; no geometry
/// publishes.
layout_snapshot layout_engine::update(element_tree& tree, layout_rect viewport,
                                      const jobs::job_options& options)
{
    if (!impl_ || !impl_->check())
    {
        layout_snapshot rejected;
        rejected.status_ = impl_ ? frame_status{frame_errc::wrong_thread} : initialization_;
        return rejected;
    }

    const layout_guard guard{impl_->busy};
    impl_->stats = {};
    diagnostics::operation_measurement scope{impl_->destinations, {"ui.layout.update", "ui.cpu"}};
    if (!impl_->dispatcher.try_with_options(options) || options.cancellation.stop_requested())
    {
        impl_->stats.failed = true;
        impl_->stats.status = {options.cancellation.stop_requested() ? frame_errc::cancelled
                                                                     : frame_errc::invalid_request};
        layout_snapshot rejected;
        rejected.status_ = impl_->stats.status;
        scope.fail();
        return rejected;
    }

    if (const auto status = tree.set_viewport(viewport); !status)
    {
        impl_->stats.failed = true;
        impl_->stats.status = status;
        layout_snapshot rejected;
        rejected.status_ = status;
        scope.fail();
        return rejected;
    }

    const auto input = tree.snapshot();
    layout_snapshot result{impl_->compute(input, options)};
    result.status_ = impl_->stats.status;
    impl_->stats.failed = !result.status_;
    if (result.status_)
    {
        result.status_ = tree.publish_layout(result);
        impl_->stats.status = result.status_;
        impl_->stats.failed = !result.status_;
    }

    if (!result.status())
    {
        scope.fail();
    }

    return result;
}

/// @brief Statistics are observational, not an automatic metrics/telemetry feed.
layout_statistics layout_engine::statistics() const
{
    if (!impl_ || !impl_->check())
    {
        layout_statistics rejected;
        rejected.failed = true;
        rejected.status = impl_ ? frame_status{frame_errc::wrong_thread} : initialization_;
        return rejected;
    }

    return impl_->stats;
}
} // namespace atlas::ui
