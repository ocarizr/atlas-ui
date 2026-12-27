/** @file @brief Checked ownership, sparse handler admission and observations. */
#include "input_state.hpp"
#include "preparation_limit.hpp"
#include <tuple>

namespace atlas::ui
{
/// @brief Return the immutable tree namespace on the checked input owner.
std::uint64_t input_session::session_id() const
{
    if (!impl_ || !impl_->check())
    {
        return {};
    }

    return impl_->session;
}

/// @brief No tree pointer or callback is copied to a worker.
input_session::impl::impl(element_tree& source, input_limits policy,
                          std::shared_ptr<std::pmr::memory_resource> resource,
                          diagnostics::services services)
    : tree(source), limits(policy), memory(std::move(resource)), drag_sources(0, memory.get()),
      drop_targets(0, memory.get()), destinations(std::move(services)), bindings(0, memory.get()),
      regions(0, memory.get()), slots(0, memory.get()), path(0, memory.get()),
      accessible(0, memory.get()), focus_nodes(0, memory.get()), focus_scopes(0, memory.get()),
      session(tree.snapshot().session())
{
    bindings.reserve(limits.max_bindings);
    path.reserve(limits.max_route_depth);
}

/// @brief Affinity is checked before busy or other mutable fields.
frame_status input_session::impl::check() const
{
    if (!jobs::is_coordinator_thread() || owner != std::this_thread::get_id())
    {
        return {frame_errc::wrong_thread};
    }

    if (busy)
    {
        return {frame_errc::invalid_state};
    }

    return {};
}

/// @brief Registration changes are boundary operations.
frame_status input_session::impl::idle() const
{
    if (const auto status = check(); !status)
    {
        return status;
    }

    if (drag_frame || terminal || (!stats.closed && !stats.failed))
    {
        return {frame_errc::invalid_state};
    }

    return {};
}

/// @brief Dispatch is unavailable after a failure until a newer frame begins.
frame_status input_session::impl::open() const
{
    if (const auto status = check(); !status)
    {
        return status;
    }

    if (terminal || stats.closed || stats.failed)
    {
        return {frame_errc::invalid_state};
    }

    return {};
}

/// @brief Sorted full identities distinguish immediate slot reuse from old handler cleanup.
const input_binding* input_session::impl::find(element_handle target) const
{
    const auto it =
        std::lower_bound(bindings.begin(), bindings.end(), target,
                         [](const input_binding& value, element_handle key)
                         {
                             return std::tie(value.target.index, value.target.generation) <
                                    std::tie(key.index, key.generation);
                         });
    return it != bindings.end() && it->target == target ? &*it : nullptr;
}

/// @brief Const lookup does not mutate registration state.
input_binding* input_session::impl::find(element_handle target)
{
    return const_cast<input_binding*>(std::as_const(*this).find(target));
}

/// @brief Validate limits before reserving metadata or borrowing a tree session.
input_session::input_session(element_tree& tree, input_limits limits,
                             std::shared_ptr<std::pmr::memory_resource> memory,
                             diagnostics::services destinations)
{
    if (!jobs::is_coordinator_thread() || !limits.max_nodes || limits.max_nodes > 65536 ||
        !limits.max_bindings || limits.max_bindings > 65536 || !limits.max_events ||
        limits.max_events > 4096 || !limits.max_route_depth || limits.max_route_depth > 65536 ||
        !limits.max_callbacks || limits.max_callbacks > 1048576 ||
        !limits.max_navigation_candidates || limits.max_navigation_candidates > 16777216)
    {
        initialization_ = {frame_errc::invalid_request};
        return;
    }

    if (!memory)
    {
        memory = {std::pmr::new_delete_resource(), [](std::pmr::memory_resource*)
                  {
                  }};
    }

    if (!tree.initialization() || !tree.try_commands())
    {
        initialization_ = {frame_errc::invalid_state};
        return;
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        initialization_ = {frame_errc::storage_exhausted};
        return;
    }

    impl_ = std::make_unique<impl>(tree, limits, std::move(memory), std::move(destinations));
    if (!impl_->session)
    {
        impl_.reset();
        initialization_ = {frame_errc::storage_exhausted};
        return;
    }

    impl_->lifetime->owner = this;
}

/// @brief Destruction releases retained callbacks; orderly lifecycle uses explicit shutdown.
input_session::~input_session()
{
    if (!impl_)
    {
        return;
    }

    impl_->lifetime->owner = nullptr;
    impl_->busy = true;
}

/// @brief A new registration cannot overwrite a pending cleanup generation.
frame_status input_session::bind(element_handle target, std::shared_ptr<input_handler> handler,
                                 interaction_options options)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    const impl::guard guard{impl_->busy};
    std::erase_if(impl_->bindings,
                  [](const auto& value)
                  {
                      return value.ended;
                  });
    if (!handler || !impl_->tree.contains(target) || impl_->find(target))
    {
        return {frame_errc::invalid_request};
    }

    if (impl_->bindings.size() == impl_->limits.max_bindings)
    {
        return {frame_errc::capacity_exceeded};
    }

    impl_->bindings.push_back({target, std::move(handler), options});
    std::sort(impl_->bindings.begin(), impl_->bindings.end(),
              [](const auto& a, const auto& b)
              {
                  return std::tie(a.target.index, a.target.generation) <
                         std::tie(b.target.index, b.target.generation);
              });
    return {};
}

/// @brief Changes become visible at the following admitted frame boundary.
frame_status input_session::configure(element_handle target, interaction_options options)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    auto* value = impl_->find(target);
    if (!value || value->retiring || value->ended)
    {
        return {frame_errc::invalid_request};
    }

    value->options = options;
    return {};
}

/// @brief Handler ownership survives until the next serial disable/end attempt.
frame_status input_session::unbind(element_handle target)
{
    if (const auto status = impl_ ? impl_->idle() : initialization_; !status)
    {
        return status;
    }

    auto* value = impl_->find(target);
    if (!value || value->ended)
    {
        return {frame_errc::invalid_request};
    }

    value->retiring = true;
    std::erase_if(impl_->accessible,
                  [target](const auto& item)
                  {
                      return item.first == target;
                  });
    std::erase_if(impl_->focus_nodes,
                  [target](const auto& node)
                  {
                      return node.target == target;
                  });
    return {};
}

/// @brief No observer can bypass the callback reentrancy contract.
std::optional<element_handle> input_session::try_focused() const
{
    if (!impl_ || !impl_->check())
    {
        return std::nullopt;
    }

    return impl_->focus_target;
}

/// @brief Return no target when access is unavailable.
element_handle input_session::focused() const
{
    if (!impl_ || !impl_->check())
    {
        return {};
    }

    return impl_->focus_target;
}

/// @brief Observe primary-pointer capture on its owner.
std::optional<element_handle> input_session::try_captured() const
{
    if (!impl_ || !impl_->check())
    {
        return std::nullopt;
    }

    return impl_->capture_target;
}

/// @brief A closed or inaccessible capture defaults to no target.
element_handle input_session::captured() const
{
    if (!impl_ || !impl_->check())
    {
        return {};
    }

    return impl_->capture_target;
}

/// @brief Observe geometric hover independently of capture.
element_handle input_session::hovered() const
{
    if (!impl_ || !impl_->check())
    {
        return {};
    }

    return impl_->hover_target;
}

/// @brief Account callback attempts rather than claiming CPU or memory utilization.
input_statistics input_session::statistics() const
{
    if (const auto status = impl_ ? impl_->check() : initialization_; !status)
    {
        input_statistics result;
        result.failed = true;
        result.status = status;
        return result;
    }

    return impl_->stats;
}
} // namespace atlas::ui
