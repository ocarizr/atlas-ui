/** @file @brief Atomic owner publication and deterministic cancellation-aware notifications. */
#include "state.hpp"
#include <algorithm>

#include <limits>
#include <new>

namespace atlas::localization::detail
{
/// @brief All callbacks and mutation are owner-affine; cancellation tokens are independently safe.
validation_result context_state::check(bool mutation) const noexcept
{
    if (owner != std::this_thread::get_id())
    {
        return validation_result::failure(
            catalog_error{catalog_errc::wrong_owner, catalog_operation::context});
    }

    if (mutation && notifying)
    {
        return validation_result::failure(
            catalog_error{catalog_errc::notifying, catalog_operation::publish});
    }

    return validation_result::success();
}

namespace
{
/// @brief Exact tag, progressively shorter parents, then explicit fallback are tried per key.
void resolve_all(const catalog& tables, std::string_view tag,
                 std::span<translation> result) noexcept
{
    // At most one entry for each distinct table, plus the explicit fallback.
    std::array<std::size_t, 129> order{};
    std::size_t count = 0;
    while (!tag.empty() && count < order.size() - 1)
    {
        for (std::size_t i = 0; i < tables.data.languages.size(); ++i)
        {
            if (tables.data.languages[i].tag == tag)
            {
                order[count++] = i;
                break;
            }
        }

        const auto separator = tag.rfind('-');
        if (separator == tag.npos)
        {
            break;
        }

        tag = tag.substr(0, separator);
    }

    for (std::size_t i = 0; i < tables.data.languages.size(); ++i)
    {
        if (count < order.size() && tables.data.languages[i].tag == tables.data.fallback)
        {
            order[count++] = i;
            break;
        }
    }

    for (std::size_t key = 0; key < tables.keys.size(); ++key)
    {
        for (const auto table : std::span{order}.first(count))
        {
            if (const auto* entry = tables.entries[table][key])
            {
                result[key] = {&tables.data.languages[table], entry};
                break;
            }
        }
    }
}

/// @brief Limits were checked at admission. Account only for successful requests.
template <class T>
std::unique_ptr<T[]> allocate_buffer(std::size_t size, publication_statistics& stats) noexcept
{
    if (!size)
    {
        return {};
    }

    std::unique_ptr<T[]> buffer{new (std::nothrow) T[size]};
    if (buffer)
    {
        ++stats.calls;
        stats.requested_bytes += sizeof(T) * size;
    }

    return buffer;
}
} // namespace

/// @brief Complete preparation before publishing a new revision.
validation_result context_state::publish(std::shared_ptr<const catalog> candidate,
                                         std::string tag) noexcept
{
    diagnostics::operation_measurement scope{sinks, {"localization.publish", "localization.cpu"}};
    if (revision == std::numeric_limits<std::uint64_t>::max())
    {
        scope.fail();
        return validation_result::failure(
            catalog_error{catalog_errc::exhausted, catalog_operation::publish});
    }

    const auto keys = candidate->keys.size();
    auto resolved_candidate = allocate_buffer<translation>(keys, allocations);
    auto notifications = allocate_buffer<std::shared_ptr<observer>>(observers.size(), allocations);
    if ((keys && !resolved_candidate) || (!observers.empty() && !notifications))
    {
        scope.fail();
        return validation_result::failure(
            catalog_error{catalog_errc::exhausted, catalog_operation::publish});
    }

    resolve_all(*candidate, tag, {resolved_candidate.get(), keys});
    std::size_t count = 0;
    for (const auto& reference : observers)
    {
        if (auto live = reference.lock(); live && live->active.load())
        {
            notifications[count++] = std::move(live);
        }
    }

    tables = std::move(candidate);
    selected.swap(tag);
    resolved.swap(resolved_candidate);
    ++revision;
    notifying = true;
    for (const auto& observer : std::span{notifications.get(), count})
    {
        if (!observer->active.load())
        {
            continue;
        }

        if (!observer->callback(revision))
        {
            diagnostics::write(sinks, diagnostics::log_level::error, "localization",
                               "change observer failed");
        }
    }

    notifying = false;
    std::erase_if(observers,
                  [](const auto& item)
                  {
                      const auto live = item.lock();
                      return !live || !live->active.load();
                  });
    return validation_result::success();
}
} // namespace atlas::localization::detail

namespace atlas::localization
{
/// @brief Registration is bounded and cannot change the active notification batch.
catalog_result<subscription>
context::subscribe(std::function<bool(std::uint64_t)> callback) noexcept
{
    const auto access = state_->check(true);
    if (const auto* error = access.error_if())
    {
        return catalog_result<subscription>::failure(*error);
    }

    std::erase_if(state_->observers,
                  [](const auto& item)
                  {
                      const auto live = item.lock();
                      return !live || !live->active.load();
                  });
    if (!callback)
    {
        return catalog_result<subscription>::failure(
            catalog_error{catalog_errc::invalid_observer, catalog_operation::observe});
    }

    if (state_->observers.size() >= 1024)
    {
        return catalog_result<subscription>::failure(
            catalog_error{catalog_errc::observer_limit, catalog_operation::observe});
    }

    auto item = std::make_shared<detail::observer>();
    item->callback = std::move(callback);
    state_->observers.push_back(item);
    return catalog_result<subscription>::success(subscription{std::move(item)});
}

/// @brief A token retains only cancellation and callback state, not a context cycle.
subscription::subscription(std::shared_ptr<detail::observer> observer)
    : observer_(std::move(observer))
{
}

/// @brief Scope exit cancels delivery before releasing callback storage.
subscription::~subscription()
{
    reset();
}

/// @brief Transfer a single registration without cancelling it.
subscription::subscription(subscription&& other) noexcept : observer_(std::move(other.observer_))
{
}

/// @brief Cancel the replaced registration before taking new ownership.
subscription& subscription::operator=(subscription&& other) noexcept
{
    if (this != &other)
    {
        reset();
        observer_ = std::move(other.observer_);
    }

    return *this;
}

/// @brief Atomic cancellation remains harmless after owner teardown.
void subscription::reset() noexcept
{
    if (observer_)
    {
        observer_->active = false;
    }

    observer_.reset();
}
} // namespace atlas::localization
