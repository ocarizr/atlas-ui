/** @file @brief Owner-affine paint lifecycle and failure-atomic immutable packet publication. */
#include "paint_state.hpp"
#include "preparation_limit.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/jobs/execution.hpp>

namespace atlas::ui
{
namespace
{
/// @brief Serialize synchronous paint operations across all early returns and diagnostics.
struct paint_guard
{
    explicit paint_guard(bool& busy) : flag{busy}
    {
        flag = true;
    } ///< Prevent reentrancy before invoking application callbacks.

    ~paint_guard()
    {
        flag = false;
    } ///< Release the coordinator after publishing all observations.

    bool& flag; ///< Engine-owned busy state.
};
} // namespace

class paint_engine::impl
{
  public:
    impl(jobs::job_dispatcher client, paint_limits policy,
         std::shared_ptr<std::pmr::memory_resource> resource, diagnostics::services services)
        : dispatcher(std::move(client)), limits(policy), memory(std::move(resource)),
          destinations(std::move(services))
    {
    } ///< No pool, graphics objects or persistent packet allocations.

    bool check() const
    {
        if (!jobs::is_coordinator_thread() || owner != std::this_thread::get_id() || busy)
        {
            return false;
        }

        return true;
    } ///< Affinity is checked before observing mutable state.

    const std::thread::id owner = std::this_thread::get_id(); ///< Sole coordinator.
    jobs::job_dispatcher dispatcher;                   ///< Borrowed shared application service.
    paint_limits limits;                               ///< Validated bounded policy.
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Shared allocation lifetime.
    diagnostics::services destinations;                ///< Optional logs and profiling.
    paint_statistics stats;                            ///< Reset before each calculation.
    bool busy = false;                                 ///< Reentrant calls are forbidden.
}; ///< Implementation details never enter native renderer contracts.

/// @brief Validate limits before allocating implementation state.
paint_engine::paint_engine(jobs::job_dispatcher dispatcher, paint_limits limits,
                           std::shared_ptr<std::pmr::memory_resource> memory,
                           diagnostics::services destinations)
{
    if (!jobs::is_coordinator_thread() || limits.max_nodes == 0 || limits.max_nodes > 65536 ||
        limits.max_chunks == 0 || limits.max_chunks > 64 || limits.min_parallel_quads == 0 ||
        limits.execution > paint_execution::chunks ||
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
    impl_->busy = true;
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.paint",
                       "paint initialized");
    impl_->busy = false;
}

/// @brief Mutable services must not be released from workers or diagnostic callbacks.
paint_engine::~paint_engine()
{
    if (!impl_ || !impl_->check())
    {
        return;
    }

    impl_->busy = true;
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.paint",
                       "paint released");
}

/// @brief No output escapes until preparation, every child, cancellation and allocation succeed.
paint_snapshot paint_engine::calculate(const element_snapshot& input,
                                       const layout_snapshot& geometry,
                                       const jobs::job_options& options)
{
    if (!impl_ || !impl_->check())
    {
        paint_snapshot rejected;
        rejected.status_ = impl_ ? frame_status{frame_errc::wrong_thread} : initialization_;
        return rejected;
    }

    const paint_guard guard{impl_->busy};
    impl_->stats = {};
    diagnostics::operation_measurement scope{impl_->destinations,
                                             {"ui.paint.calculate", "ui.phase"}};
    const auto reject = [&](frame_status status)
    {
        scope.fail();
        impl_->stats.failed = true;
        impl_->stats.status = status;
        diagnostics::write(impl_->destinations, diagnostics::log_level::warning, "ui.paint",
                           "paint preparation failed");
        paint_snapshot rejected;
        rejected.status_ = status;
        return rejected;
    };
    if (options.cancellation.stop_requested())
    {
        return reject({frame_errc::cancelled});
    }

    if (!impl_->dispatcher.try_with_options(options))
    {
        return reject({frame_errc::invalid_request});
    }

    if (input.elements().size() > impl_->limits.max_nodes)
    {
        return reject({frame_errc::capacity_exceeded});
    }

    impl_->stats.visited_nodes = input.elements().size();
    if (!detail::preparation_limit::admit(impl_->memory.get()))
    {
        return reject({frame_errc::storage_exhausted});
    }

    detail::paint_preparation prepared{impl_->memory.get()};
    {
        diagnostics::operation_measurement prepare{impl_->destinations,
                                                   {"ui.paint.order_clip", "ui.cpu"}};
        if (const auto status = detail::prepare_paint(input, geometry, impl_->memory.get(),
                                                      options.cancellation, prepared);
            !status)
        {
            prepare.fail();
            return reject(status);
        }
    }
    if (options.cancellation.stop_requested())
    {
        return reject({frame_errc::cancelled});
    }

    if (!detail::preparation_limit::admit(impl_->memory.get()))
    {
        return reject({frame_errc::storage_exhausted});
    }

    auto data = std::make_shared<detail::paint_data>(impl_->memory);
    data->session = input.session();
    data->revision = input.revision();
    data->viewport = input.viewport();
    if (!detail::preparation_limit::admit(impl_->memory.get()))
    {
        return reject({frame_errc::storage_exhausted});
    }

    data->values.resize(prepared.inputs.size());
    {
        diagnostics::operation_measurement numeric{impl_->destinations,
                                                   {"ui.paint.tessellate", "ui.cpu"}};
        const auto status = detail::execute_paint(prepared, *data, impl_->dispatcher, impl_->limits,
                                                  options, impl_->stats, impl_->destinations);
        if (!status)
        {
            numeric.fail();
            return reject(status);
        }
    }
    if (options.cancellation.stop_requested())
    {
        return reject({frame_errc::cancelled});
    }

    impl_->stats.quads = data->values.size();
    paint_snapshot result;
    result.data_ = std::move(data);
    return result;
}

/// @brief No unsynchronized access to the coordinator's statistics is supported.
paint_statistics paint_engine::statistics() const
{
    if (!impl_ || !impl_->check())
    {
        paint_statistics rejected;
        rejected.failed = true;
        rejected.status = impl_ ? frame_status{frame_errc::wrong_thread} : initialization_;
        return rejected;
    }

    return impl_->stats;
}

/// @brief Default and moved-from snapshots have no source identity.
std::uint64_t paint_snapshot::session() const noexcept
{
    return data_ ? data_->session : 0;
}

/// @brief Geometry revision does not claim to version independent appearance edits.
std::uint64_t paint_snapshot::revision() const noexcept
{
    return data_ ? data_->revision : 0;
}

/// @brief Logical source extent accompanies projection and clip conversion.
layout_rect paint_snapshot::viewport() const noexcept
{
    return data_ ? data_->viewport : layout_rect{};
}

/// @brief Copies retain complete immutable storage without retaining the source tree.
std::span<const paint_quad> paint_snapshot::quads() const noexcept
{
    return data_ ? std::span<const paint_quad>{data_->values} : std::span<const paint_quad>{};
}
} // namespace atlas::ui
