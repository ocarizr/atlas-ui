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
    return impl_->check() ? impl_->publication : 0;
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
            return {};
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
        return;
    }

    hosts.reserve(limits.max_hosts);
    admitted = session != 0;
}

/// @brief Reentry and foreign-thread access are rejected before mutable state is read.
bool generation_session::impl::check() const
{
    return admitted && jobs::is_coordinator_thread() && owner == std::this_thread::get_id() &&
           !busy;
}

/// @brief Validate host exclusivity and source layout before registering a new owner route.
std::size_t generation_session::impl::add(ui::element_handle target, const mvvm::schema& schema,
                                          mvvm::collection_handle collection,
                                          const mvvm::collection_view& source,
                                          entry_factory factory, const generation_policy& policy,
                                          bool widget)
{
    if (!check() || !tree.contains(target) || !schema.describe(collection))
    {
        return invalid_host;
    }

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
        return invalid_host;
    }

    auto host = std::make_unique<detail::generation_host>(target, schema, collection, source,
                                                          std::move(factory), policy, memory.get());
    host->placement = widget;
    if (policy.virtualization)
    {
        host->virtualized = detail::make_generation_virtual(schema, collection, policy, limits);
        if (!host->virtualized)
        {
            return invalid_host;
        }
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
    if (!impl_->check())
    {
        return invalid_host;
    }

    if (!model)
    {
        return invalid_host;
    }

    const auto id = impl_->add(host, model->description(), collection, model->capture(collection),
                               std::move(factory), policy);
    if (id == invalid_host)
    {
        return invalid_host;
    }

    auto& value = *impl_->hosts[id];
    value.subscription =
        model->subscribe(collection, std::make_shared<detail::generation_observer>(value.dirty));
    if (!value.subscription.sequence)
    {
        impl_->hosts.pop_back();
        return invalid_host;
    }

    value.model = std::move(model);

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
    if (!impl_->check())
    {
        return invalid_host;
    }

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
bool generation_session::replace(std::size_t id, const mvvm::collection_view& source)
{
    if (!impl_->check() || id >= impl_->hosts.size())
    {
        return {};
    }

    auto& host = (*impl_->hosts[id]);
    if (host.model || source.collection() != host.collection)
    {
        return false;
    }

    host.pending = source;
    host.dirty->value = true;
    host.dirty->source = true;
    return true;
}

/// @brief Externally mutated entry-local state uses an explicit later publication boundary.
bool generation_session::invalidate(std::size_t id)
{
    if (!impl_->check() || id >= impl_->hosts.size())
    {
        return {};
    }

    (*impl_->hosts[id]).dirty->value = true;
    return true;
}

/// @brief Borrow logical-order observation only until the next successful publication.
std::span<const entry_ticket> generation_session::entries(std::size_t id) const
{
    if (!impl_->check() || id >= impl_->hosts.size())
    {
        return {};
    }

    return (*impl_->hosts[id]).tickets;
}

/// @brief Reject foreign, speculative and retired binding generations.
bool generation_session::accepts(const entry_ticket& ticket) const
{
    if (!impl_->check() || ticket.session != impl_->session || ticket.host >= impl_->hosts.size())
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
        return {};
    }

    const auto& host = *impl_->hosts[ticket.host];
    const auto index = static_cast<std::size_t>(
        std::find(host.tickets.begin(), host.tickets.end(), ticket) - host.tickets.begin());
    const auto& names = host.entries[index]->names;
    const auto found = names.find(std::string{id});
    if (found == names.end())
    {
        return {};
    }

    const auto target = found->second;
    if (!impl_->tree.contains(target))
    {
        return {};
    }

    return target;
}

/// @brief Selection follows full source identities even when fixed capacity excludes the item.
bool generation_session::select(std::size_t id, mvvm::item_handle item, bool selected)
{
    if (!impl_->check() || id >= impl_->hosts.size())
    {
        return {};
    }

    auto& host = (*impl_->hosts[id]);
    const auto source = host.model ? host.model->capture(host.collection) : host.source;
    if (!detail::generation_contains(source, item))
    {
        return false;
    }

    const auto found = std::find(host.selection.begin(), host.selection.end(), item);
    if (!selected)
    {
        if (found != host.selection.end())
        {
            host.selection.erase(found);
        }

        return true;
    }

    if (found != host.selection.end())
    {
        return true;
    }

    std::size_t count = 0;
    for (const auto& value : impl_->hosts)
    {
        count += value->selection.size();
    }

    if (count == impl_->limits.max_selected)
    {
        return false;
    }

    host.selection.push_back(item);
    return true;
}

/// @brief Source-only selection is observable independently of realized entry membership.
bool generation_session::selected(std::size_t id, mvvm::item_handle item) const
{
    if (!impl_->check() || id >= impl_->hosts.size())
    {
        return {};
    }

    const auto& values = (*impl_->hosts[id]).selection;
    return std::find(values.begin(), values.end(), item) != values.end();
}

} // namespace atlas::ui_content
