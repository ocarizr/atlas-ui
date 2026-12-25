/** @file @brief Tree session lifetime, validated identity and read-only observations. */
#include "tree_state.hpp"
#include <atomic>

namespace atlas::ui
{
namespace
{
/// @brief Exhaustion fails rather than wrapping into another live or retained session identity.
std::uint64_t new_session()
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load(std::memory_order_relaxed);
    while (value != std::numeric_limits<std::uint64_t>::max())
    {
        if (next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed))
        {
            return value;
        }
    }

    return 0;
}
} // namespace

/// @brief Fixed scratch permits subtree removal/invalidation without additional allocations.
element_tree::impl::impl(std::uint64_t id, tree_limits limits,
                         std::shared_ptr<std::pmr::memory_resource> resource,
                         diagnostics::services services)
    : session(id), memory(std::move(resource)), destinations(std::move(services)),
      slots(0, memory.get()), free(0, memory.get()), work(0, memory.get())
{
    if (!detail::preparation_limit::admit(memory.get()))
    {
        return;
    }

    slots.resize(limits.max_elements);
    if (!detail::preparation_limit::admit(memory.get()))
    {
        return;
    }

    free.reserve(limits.max_elements);
    if (!detail::preparation_limit::admit(memory.get()))
    {
        return;
    }

    work.reserve(limits.max_elements);
    for (auto index = limits.max_elements; index != 0; --index)
    {
        free.push_back(index - 1);
    }
}

/// @brief Read the immutable thread identity before accessing mutable state.
frame_status element_tree::impl::check() const noexcept
{
    if (owner != std::this_thread::get_id())
    {
        return {frame_errc::wrong_thread};
    }

    if (busy)
    {
        return {frame_errc::invalid_state};
    }

    return {};
}

/// @brief Session and generation together prevent accidental cross-tree identity aliasing.
bool element_tree::impl::live(element_handle target) const noexcept
{
    return target.session == session && target.index < slots.size() &&
           slots[target.index].entity != entt::null &&
           slots[target.index].generation == target.generation;
}

/// @brief Never dereference an unvalidated public identity.
std::uint32_t element_tree::impl::require(element_handle target) const
{
    if (!live(target))
    {
        return none;
    }

    return target.index;
}

/// @brief Missing hierarchy links use the canonical empty public identity.
element_handle element_tree::impl::handle(std::uint32_t index) const noexcept
{
    return index == none ? element_handle{}
                         : element_handle{index, slots[index].generation, session};
}

/// @brief Registry access remains private and serialized by the tree owner.
element_tree::impl::node& element_tree::impl::at(std::uint32_t index)
{
    return registry.get<node>(slots[index].entity);
}

/// @brief Const access does not imply permission for concurrent registry reads.
const element_tree::impl::node& element_tree::impl::at(std::uint32_t index) const
{
    return registry.get<node>(slots[index].entity);
}

/// @brief Applications choose PMR policy; EnTT entity/component allocations are separate.
element_tree::element_tree(tree_limits limits, std::shared_ptr<std::pmr::memory_resource> memory,
                           diagnostics::services destinations)
{
    if (limits.max_elements == 0 || limits.max_elements > 65536)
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

    const auto id = new_session();
    if (id == 0)
    {
        initialization_ = {frame_errc::capacity_exceeded};
        return;
    }

    if (!detail::preparation_limit::admit(memory.get()))
    {
        initialization_ = {frame_errc::storage_exhausted};
        return;
    }

    impl_ = std::make_unique<impl>(id, limits, memory, destinations);
    if (impl_->free.empty())
    {
        initialization_ = {frame_errc::storage_exhausted};
        impl_.reset();
        return;
    }

    impl_->commands.reset(new command_buffer{impl_->session, &impl_->busy, limits.commands,
                                             std::move(memory), std::move(destinations)});
    initialization_ = impl_->commands->initialization();
    if (!initialization_)
    {
        impl_.reset();
        return;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.tree",
                       "tree initialized");
}

/// @brief Owner-affine destruction must not be invoked from a diagnostic callback.
element_tree::~element_tree()
{
    if (!access())
    {
        return;
    }

    const impl::guard guard{impl_->busy};
    diagnostics::write(impl_->destinations, diagnostics::log_level::debug, "ui.tree",
                       "tree released");
}

/// @brief Check construction before dereferencing any private storage.
frame_status element_tree::access() const noexcept
{
    return impl_ ? impl_->check() : initialization_;
}

/// @brief The mutable producer cannot be borrowed during a guarded tree operation.
command_buffer* element_tree::try_commands() noexcept
{
    return access() ? impl_->commands.get() : nullptr;
}

/// @brief Queries return values, not mutable component pointers.
bool element_tree::contains(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    return impl_->live(target);
}

/// @brief Capacity and live occupancy are distinct.
std::size_t element_tree::size() const
{
    if (!access())
    {
        return {};
    }

    return impl_->count;
}

/// @brief Observe only committed topology.
element_handle element_tree::parent(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->handle(impl_->at(target.index).parent);
}

/// @brief Traverse children in creation/reparent insertion order.
element_handle element_tree::first_child(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->handle(impl_->at(target.index).first);
}

/// @brief Independent roots have no sibling chain.
element_handle element_tree::next_sibling(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->handle(impl_->at(target.index).next);
}

/// @brief Sealed and unsealed commands remain invisible until apply succeeds.
requested_properties element_tree::requested(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->at(target.index).requested;
}

/// @brief Reject inaccessible or stale targets without exposing default state as live data.
std::optional<requested_properties> element_tree::try_requested(element_handle target) const
{
    if (!contains(target))
    {
        return std::nullopt;
    }

    return requested(target);
}

/// @brief Observe only committed text on the owner thread.
std::string_view element_tree::text(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    const auto& caption = impl_->at(target.index).text;
    return caption ? std::string_view{*caption} : std::string_view{};
}

/// @brief Invalidation accumulates until explicit acknowledgment.
invalidation element_tree::dirty(element_handle target) const
{
    if (!access())
    {
        return {};
    }

    if (!impl_->live(target))
    {
        return {};
    }

    return impl_->at(target.index).dirty;
}

/// @brief Reject inaccessible or stale targets without exposing default state as live data.
std::optional<invalidation> element_tree::try_dirty(element_handle target) const
{
    if (!contains(target))
    {
        return std::nullopt;
    }

    return dirty(target);
}

/// @brief Consumers acknowledge only work they have actually processed.
frame_status element_tree::acknowledge(element_handle target)
{
    if (const auto status = access(); !status)
    {
        return status;
    }

    if (!impl_->live(target))
    {
        return {frame_errc::invalid_request};
    }

    impl_->at(target.index).dirty = {false, false};
    return {};
}

/// @brief A tree has one serial stream, preserving frame-wide conflict history.
command_buffer& element_tree::commands()
{
    if (auto* stream = try_commands())
    {
        return *stream;
    }

    static thread_local command_buffer rejected{command_limits{0, 0, 0}};
    return rejected;
}
} // namespace atlas::ui
