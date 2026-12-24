/** @file @brief Immutable publication and synchronized bounded request admission. */
#include <atlas/accessibility/channel.hpp>
#include <mutex>
#include <thread>
#include <utility>

namespace atlas::accessibility
{
/// @brief Native readers share values only, never UI owner callbacks.
class channel::impl
{
  public:
    limits bounds;                                      ///< Validated budgets.
    diagnostics::services sinks;                        ///< Optional owner instrumentation.
    std::thread::id owner = std::this_thread::get_id(); ///< Publication affinity.
    mutable std::mutex mutex; ///< Protect snapshot, queue and disconnection together.
    std::shared_ptr<const snapshot> current;      ///< Immutable published view.
    std::vector<accessibility::request> requests; ///< Bounded action values.
    bool closed = false;                          ///< Terminal disconnect.
};

/// @brief Adopt already validated nodes without materializing another tree.
snapshot::snapshot(std::vector<node> nodes) : nodes_(std::move(nodes))
{
}

/// @brief Snapshot values remain stable while retained.
std::span<const node> snapshot::nodes() const noexcept
{
    return nodes_;
}

/// @brief Generation-safe linear lookup avoids sparse high-slot allocations.
const node* snapshot::find(identity id) const noexcept
{
    for (const auto& value : nodes_)
    {
        if (value.id == id)
        {
            return &value;
        }
    }

    return nullptr;
}

/// @brief Default budgets satisfy the channel contract by construction.
channel::channel(diagnostics::services sinks) : channel(limits{}, std::move(sinks))
{
}

/// @brief Reject invalid custom budgets before constructing any queue or publication state.
channel_result<std::shared_ptr<channel>> channel::create(limits bounds, diagnostics::services sinks)
{
    if (!bounds.max_nodes || bounds.max_nodes > 65536 || !bounds.max_requests ||
        bounds.max_requests > 65536 || !bounds.max_text_bytes || bounds.max_text_bytes > 67'108'864)
    {
        return channel_result<std::shared_ptr<channel>>::failure(channel_error::invalid_limits);
    }

    return channel_result<std::shared_ptr<channel>>::success(
        std::shared_ptr<channel>{new channel{bounds, std::move(sinks)}});
}

/// @brief Bound queue memory before admitting any client request.
channel::channel(limits bounds, diagnostics::services sinks) : impl_(std::make_unique<impl>())
{
    impl_->bounds = bounds;
    impl_->sinks = std::move(sinks);
    impl_->requests.reserve(bounds.max_requests);
}

/// @brief Retained snapshots do not borrow this endpoint.
channel::~channel() = default;

/// @brief Validation failure preserves the old publication and pending commands.
channel_result<void> channel::publish(std::vector<node> nodes)
{
    diagnostics::operation_measurement trace{impl_->sinks, {"accessibility.publish", "ui.cpu"}};
    if (impl_->owner != std::this_thread::get_id())
    {
        trace.fail();
        return channel_result<void>::failure(channel_error::wrong_thread);
    }

    auto checked = validate(nodes, impl_->bounds);
    if (!checked.has_value())
    {
        trace.fail();
        return checked;
    }

    auto prepared = std::make_shared<const snapshot>(std::move(nodes));
    std::lock_guard lock{impl_->mutex};
    if (impl_->closed)
    {
        trace.fail();
        return channel_result<void>::failure(channel_error::closed);
    }

    impl_->current = std::move(prepared);
    return channel_result<void>::success();
}

/// @brief Acquire owned immutable storage under a short lock.
std::shared_ptr<const snapshot> channel::read() const
{
    std::lock_guard lock{impl_->mutex};
    return impl_->current;
}

/// @brief Unsupported, stale, disabled and overflow requests do not evict admitted work.
bool channel::request(accessibility::request value)
{
    std::lock_guard lock{impl_->mutex};
    const auto* source = impl_->current ? impl_->current->find(value.target) : nullptr;
    if (!source || !supports(*source, value.operation) || impl_->closed ||
        impl_->requests.size() == impl_->bounds.max_requests)
    {
        return false;
    }

    impl_->requests.push_back(value);
    return true;
}

/// @brief Drop requests invalidated by intervening owner publications before dispatch.
channel_result<std::vector<accessibility::request>> channel::take_requests()
{
    /// @brief Only the owner may take the revalidated batch.
    using drain_result = channel_result<std::vector<accessibility::request>>;
    diagnostics::operation_measurement trace{impl_->sinks, {"accessibility.drain", "ui.dispatch"}};
    if (impl_->owner != std::this_thread::get_id())
    {
        trace.fail();
        return drain_result::failure(channel_error::wrong_thread);
    }

    std::vector<accessibility::request> output;
    std::unique_lock lock{impl_->mutex};
    // Never allocate while holding the client lock. Only the owner can remove requests.
    // One retry at the admission limit covers any concurrent arrivals during reservation.
    while (output.capacity() < impl_->requests.size())
    {
        const auto capacity =
            output.capacity() == 0 ? impl_->requests.size() : impl_->bounds.max_requests;
        lock.unlock();
        output.reserve(capacity);
        lock.lock();
    }

    for (const auto& value : impl_->requests)
    {
        const auto* source = impl_->current ? impl_->current->find(value.target) : nullptr;
        if (source && supports(*source, value.operation))
        {
            output.push_back(value);
        }
    }

    impl_->requests.clear();
    return drain_result::success(std::move(output));
}

/// @brief Disconnect atomically; queries retain old values but cannot execute old actions.
channel_result<void> channel::close()
{
    if (impl_->owner != std::this_thread::get_id())
    {
        return channel_result<void>::failure(channel_error::wrong_thread);
    }

    std::lock_guard lock{impl_->mutex};
    impl_->closed = true;
    impl_->current.reset();
    impl_->requests.clear();
    return channel_result<void>::success();
}
} // namespace atlas::accessibility
