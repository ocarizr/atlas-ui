/** @file @brief Observable and immutable generation sources with bounded logical owner state. */
#include "generation_state.hpp"
#include <algorithm>
#include <atomic>
#include <limits>

namespace atlas::ui_content
{
/// @brief Cached presentations observe only completely published generated state.
std::uint64_t generation_session::revision() const
{
    impl_->check();
    return impl_->publication;
}

namespace
{
/// @brief Exhaustion rejects new sessions rather than reviving a prior lifetime.
std::uint64_t generation_identity()
{
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load();
    do
    {
        if (value == std::numeric_limits<std::uint64_t>::max())
        {
            throw std::overflow_error("generation session identities exhausted");
        }
    } while (!next.compare_exchange_weak(value, value + 1));

    return value;
}
} // namespace

/// @brief Validate hard ceilings before reserving aggregate owner metadata.
generation_session::impl::impl(ui::element_tree& target, ui::input_session& routes,
                               generation_limits policy,
                               std::shared_ptr<std::pmr::memory_resource> resource,
                               diagnostics::services services)
    : tree(target), input(routes), limits(policy),
      memory(resource ? std::move(resource)
                      : std::shared_ptr<std::pmr::memory_resource>{std::pmr::new_delete_resource(),
                                                                   [](std::pmr::memory_resource*)
                                                                   {
                                                                   }}),
      destinations(std::move(services)), hosts(0, memory.get()), session(generation_identity())
{
    if (!limits.max_hosts || limits.max_hosts > 64 || !limits.max_cells ||
        limits.max_cells > 4096 || !limits.max_nodes_per_cell || limits.max_nodes_per_cell > 4096 ||
        !limits.max_bindings_per_cell || limits.max_bindings_per_cell > 4096 ||
        !limits.max_resources_per_cell || limits.max_resources_per_cell > 4096 ||
        limits.max_selected > 4096 || limits.max_local_models > 4096 ||
        limits.max_events_per_cell > 4096 || !limits.max_logical_cells ||
        limits.max_logical_cells > 65536 || input.session_id() != tree.snapshot().session())
    {
        throw std::invalid_argument("invalid generation limits or owner session");
    }

    hosts.reserve(limits.max_hosts);
}

/// @brief Reentry and foreign-thread access are rejected before mutable state is read.
void generation_session::impl::check() const
{
    jobs::require_coordinator_thread();
    if (owner != std::this_thread::get_id() || busy)
    {
        throw std::logic_error("generation requires its non-reentrant owner");
    }
}

/// @brief Host IDs are scoped to one generation session.
detail::generation_host& generation_session::impl::host(std::size_t id) const
{
    check();
    return *hosts.at(id);
}

/// @brief Validate host exclusivity and source layout before registering a new owner route.
std::size_t generation_session::impl::add(ui::element_handle target, const mvvm::schema& schema,
                                          mvvm::collection_handle collection,
                                          const mvvm::collection_view& source,
                                          entry_factory factory, const generation_policy& policy,
                                          bool widget)
{
    check();
    (void)schema.describe(collection);
    const auto panel = tree.panel(target);
    const auto* scroll = std::get_if<ui::scroll_layout>(&panel);
    const bool valid_panel = widget ? std::holds_alternative<ui::overlay_layout>(panel)
                             : policy.virtualization
                                 ? scroll && scroll->vertical && !scroll->horizontal
                                 : std::holds_alternative<ui::horizontal_layout>(panel) ||
                                       std::holds_alternative<ui::vertical_layout>(panel) ||
                                       std::holds_alternative<ui::grid_layout>(panel);
    if (hosts.size() == limits.max_hosts || tree.first_child(target).generation ||
        policy.capacity > generation_capacity::fixed ||
        policy.empty > empty_cell_policy::explicit_cells ||
        (policy.capacity == generation_capacity::dynamic &&
         (policy.count || policy.empty != empty_cell_policy::available)) ||
        (policy.capacity == generation_capacity::fixed &&
         policy.count > (policy.virtualization ? limits.max_logical_cells : limits.max_cells)) ||
        !valid_panel ||
        std::any_of(hosts.begin(), hosts.end(),
                    [target](const auto& h)
                    {
                        return h->target == target;
                    }) ||
        source.collection() != collection)
    {
        throw std::invalid_argument("invalid generated host, capacity or source");
    }

    auto host = std::make_unique<detail::generation_host>(target, schema, collection, source,
                                                          std::move(factory), policy, memory.get());
    if (policy.virtualization)
    {
        host->virtualized = detail::make_generation_virtual(schema, collection, policy, limits);
    }

    hosts.push_back(std::move(host));
    return hosts.size() - 1;
}

/// @brief Borrow live UI owners and retain only the shared allocator/diagnostic services.
generation_session::generation_session(ui::element_tree& tree, ui::input_session& input,
                                       generation_limits limits,
                                       std::shared_ptr<std::pmr::memory_resource> memory,
                                       diagnostics::services destinations)
    : impl_(std::make_unique<impl>(tree, input, limits, std::move(memory), std::move(destinations)))
{
}

/// @brief Owner destruction unsubscribes sources without invoking user callbacks.
generation_session::~generation_session()
{
    if (impl_->owner != std::this_thread::get_id() || impl_->busy)
    {
        std::terminate();
    }

    for (const auto& host : impl_->hosts)
    {
        if (host->virtualized)
        {
            host->virtualized->navigation->active = false;
            host->virtualized->navigation->source.reset();
        }

        for (const auto& entry : host->entries)
        {
            entry->active = false;
        }
    }
}

/// @brief One subscription per host marks later synchronization dirty.
std::size_t generation_session::add(ui::element_handle host,
                                    std::shared_ptr<mvvm::view_model> model,
                                    mvvm::collection_handle collection, entry_factory factory,
                                    const generation_policy& policy)
{
    impl_->check();
    if (!model)
    {
        throw std::invalid_argument("missing generated model");
    }

    const auto id = impl_->add(host, model->description(), collection, model->capture(collection),
                               std::move(factory), policy);
    auto& value = *impl_->hosts[id];
    try
    {
        value.subscription = model->subscribe(
            collection, std::make_shared<detail::generation_observer>(value.dirty));
        value.model = std::move(model);
    }
    catch (...)
    {
        impl_->hosts.pop_back();
        throw;
    }

    return id;
}

/// @brief Immutable source mode installs no subscriptions or reverse-write target.
std::size_t generation_session::add(ui::element_handle host, const mvvm::schema& schema,
                                    mvvm::collection_handle collection,
                                    const mvvm::collection_view& source, entry_factory factory,
                                    const generation_policy& policy)
{
    return impl_->add(host, schema, collection, source, std::move(factory), policy);
}

/// @brief Use the existing one-slot publication path without a document model or collection item.
std::size_t generation_session::mount_widget(ui::element_handle host, entry_factory factory)
{
    impl_->check();
    static const auto schema =
        mvvm::compile({.name = "widget_placement", .collections = {{.name = "placement"}}});
    const auto slot = schema.collection("placement");
    mvvm::view_model empty{schema, {}, impl_->memory, impl_->destinations};
    return impl_->add(host, schema, slot, empty.capture(slot), std::move(factory),
                      {.capacity = generation_capacity::fixed,
                       .count = 1,
                       .empty = empty_cell_policy::explicit_cells},
                      true);
}

/// @brief Replacement retains only one pending immutable source.
void generation_session::replace(std::size_t id, const mvvm::collection_view& source)
{
    auto& host = impl_->host(id);
    if (host.model || source.collection() != host.collection)
    {
        throw std::invalid_argument("invalid immutable generation replacement");
    }

    host.pending = source;
    host.dirty->value = true;
    host.dirty->source = true;
}

/// @brief Externally mutated entry-local state uses an explicit later publication boundary.
void generation_session::invalidate(std::size_t id)
{
    impl_->host(id).dirty->value = true;
}

/// @brief Borrow logical-order observation only until the next successful publication.
std::span<const entry_ticket> generation_session::entries(std::size_t id) const
{
    return impl_->host(id).tickets;
}

/// @brief Reject foreign, speculative and retired binding generations.
bool generation_session::accepts(const entry_ticket& ticket) const
{
    impl_->check();
    if (ticket.session != impl_->session || ticket.host >= impl_->hosts.size())
    {
        return false;
    }

    const auto& tickets = impl_->hosts[ticket.host]->tickets;
    return std::find(tickets.begin(), tickets.end(), ticket) != tickets.end() &&
           impl_->tree.contains(ticket.root);
}

/// @brief Scoped lookup never exposes another entry sharing the same authored local ID.
ui::element_handle generation_session::find(const entry_ticket& ticket, std::string_view id) const
{
    if (!accepts(ticket))
    {
        throw std::invalid_argument("stale generated entry ticket");
    }

    const auto& host = *impl_->hosts[ticket.host];
    const auto index = static_cast<std::size_t>(
        std::find(host.tickets.begin(), host.tickets.end(), ticket) - host.tickets.begin());
    const auto target = host.entries[index]->names.at(std::string{id});
    if (!impl_->tree.contains(target))
    {
        throw std::invalid_argument("removed generated descendant");
    }

    return target;
}

/// @brief Selection follows full source identities even when fixed capacity excludes the item.
void generation_session::select(std::size_t id, mvvm::item_handle item, bool selected)
{
    auto& host = impl_->host(id);
    const auto source = host.model ? host.model->capture(host.collection) : host.source;
    if (!detail::generation_contains(source, item))
    {
        throw std::invalid_argument("stale selected item");
    }

    const auto found = std::find(host.selection.begin(), host.selection.end(), item);
    if (!selected)
    {
        if (found != host.selection.end())
        {
            host.selection.erase(found);
        }

        return;
    }

    if (found != host.selection.end())
    {
        return;
    }

    std::size_t count = 0;
    for (const auto& value : impl_->hosts)
    {
        count += value->selection.size();
    }

    if (count == impl_->limits.max_selected)
    {
        throw std::overflow_error("generated selection admission exhausted");
    }

    host.selection.push_back(item);
}

/// @brief Source-only selection is observable independently of realized entry membership.
bool generation_session::selected(std::size_t id, mvvm::item_handle item) const
{
    const auto& values = impl_->host(id).selection;
    return std::find(values.begin(), values.end(), item) != values.end();
}

} // namespace atlas::ui_content
