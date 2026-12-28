/** @file @brief Bounded generation owner state and isolated entry staging leases. */
#pragma once
#include "generation_virtual_state.hpp"
#include <atlas/jobs/execution.hpp>
#include <atlas/jobs/job_policy.hpp>
#include <atlas/ui_content/item_generation.hpp>
#include <map>
#include <thread>

namespace atlas::ui_content::detail
{
/// @brief Weak source notifications retain no model/session ownership cycle.
struct generation_dirty
{
    bool value = true;  ///< Publication required, including initial construction.
    bool source = true; ///< Rebuild exact geometry only when collection data changes.
};

/// @brief One collection notification coalesces to one later owner update.
class generation_observer final : public mvvm::observer
{
  public:
    explicit generation_observer(std::weak_ptr<generation_dirty> state) : state_(std::move(state))
    {
    } ///< Borrow the source dirty flag weakly.

    bool on_notify(const mvvm::notification&, mvvm::view_model&) override
    {
        if (const auto state = state_.lock())
        {
            state->value = true;
            state->source = true;
        }

        return true;
    } ///< Never mutate UI or register subscriptions during model dispatch.
  private:
    std::weak_ptr<generation_dirty> state_; ///< Inert after source retirement.
};

/// @brief Entry resources remain retained by retired input handlers through lifecycle cleanup.
struct generation_entry
{
    entry_ticket ticket;       ///< Exact future/published association.
    ui::element_handle cell{}; ///< Outer virtual clip box; empty for retained stack/grid entries.
    std::size_t index = 0; ///< Published logical ordinal, updated only after successful staging.
    std::shared_ptr<generation_navigation> navigation{}; ///< Optional virtual logical bookmark.
    std::map<std::string, ui::element_handle, std::less<>> names; ///< Bounded scoped local IDs.
    std::vector<ui::element_handle> bindings;     ///< Retired together with this subtree.
    std::vector<std::shared_ptr<void>> resources; ///< Bounded explicit RAII ownership.
    std::size_t nodes = 0;                        ///< Admitted subtree size.
    bool root_bound = false; ///< Avoid duplicate default focus root registration.
    bool active = true;      ///< Retirement prevents new callbacks from using an old entry context.
};

/// @brief Factory facade borrows one transaction, one capture and one candidate entry.
struct entry_draft
{
    ui::subtree_transaction& edit;           ///< Aggregate unpublished tree/input candidate.
    const mvvm::collection_view& source;     ///< Candidate immutable source version.
    std::shared_ptr<generation_entry> entry; ///< Lease retained through handler retirement.
    const generation_limits& limits;         ///< Shared per-cell admission limits.
    bool creating;    ///< Existing entry metadata is immutable during refresh.
    bool placement{}; ///< Standalone widgets have no collection record.
    bool rejected{};  ///< Discard the draft when any callback or mutation fails.
    bool require_local(ui::element_handle target) const; ///< Reject cross-entry mutation.
};

/// @brief One host retains one publication capture and at most one pending immutable replacement.
struct generation_host
{
    bool placement{};                        ///< A direct widget mount owns one interactive slot.
    ui::element_handle target;               ///< Authored stack/grid host.
    std::shared_ptr<mvvm::view_model> model; ///< Null for immutable-only source.
    mvvm::schema schema;                     ///< Immutable compiled field metadata.
    mvvm::collection_handle collection;      ///< Resolved source slot.
    mvvm::collection_view source;            ///< Last successful captured publication.
    std::optional<mvvm::collection_view> pending; ///< Read-only source replacement.
    entry_factory factory;    ///< Compiled native/template construction and refresh.
    generation_policy policy; ///< Authored logical capacity and absence rules.
    std::shared_ptr<generation_virtual_state> virtualized{}; ///< Optional vertical geometry owner.
    generation_statistics stats{}; ///< Last successful logical/realized publication.
    std::shared_ptr<generation_dirty> dirty =
        std::make_shared<generation_dirty>(); ///< Observer target.
    mvvm::subscription subscription{};        ///< Released before model ownership.
    std::pmr::vector<std::shared_ptr<generation_entry>>
        entries;                                   ///< Realized cells in source order.
    std::pmr::vector<entry_ticket> tickets;        ///< Contiguous public observation.
    std::pmr::vector<mvvm::item_handle> selection; ///< Durable source selections within budget.

    generation_host(ui::element_handle host, const mvvm::schema& layout,
                    mvvm::collection_handle slot, const mvvm::collection_view& capture,
                    entry_factory create, const generation_policy& capacity,
                    std::pmr::memory_resource* memory)
        : target(host), schema(layout), collection(slot), source(capture),
          factory(std::move(create)), policy(capacity), entries(0, memory), tickets(0, memory),
          selection(0, memory)
    {
    } ///< Initialize bounded PMR transport before subscription.

    ~generation_host()
    {
        if (model)
        {
            model->unsubscribe(subscription);
        }
    } ///< No user callbacks on source retirement.
};

/// @brief Find complete insertion identity; removed/reinserted keys are distinct records.
bool generation_contains(const mvvm::collection_view& source, mvvm::item_handle item);
} // namespace atlas::ui_content::detail

namespace atlas::ui_content
{
/// @brief Mutable generation state is confined to the creating coordinator thread.
class generation_session::impl
{
  public:
    impl(ui::element_tree& tree, ui::input_session& input, generation_limits limits,
         std::shared_ptr<std::pmr::memory_resource> memory,
         diagnostics::services destinations); ///< Validate aggregate hard ceilings.
    bool check() const; ///< Affinity/reentry checks precede mutable owner observations.
    std::size_t add(ui::element_handle target, const mvvm::schema& schema,
                    mvvm::collection_handle collection, const mvvm::collection_view& source,
                    entry_factory factory, const generation_policy& policy,
                    bool widget = false);              ///< Stage source registration.
    bool publish(const std::stop_token& cancellation); ///< All dirty hosts share one commit.
    ui::element_tree& tree;                            ///< Borrowed live owner.
    ui::input_session& input;                          ///< Borrowed live routing owner.
    generation_limits limits;                          ///< Validated aggregate policy.
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Outlives PMR metadata.
    diagnostics::services destinations;                ///< Shared diagnostic/profiling endpoints.
    std::pmr::vector<std::unique_ptr<detail::generation_host>> hosts; ///< Bounded host count.
    ui::element_handle pending_focus{}; ///< Restore after the next input capture.
    bool restore = false;               ///< A removed logical focus requires fallback.
    bool admitted{};                    ///< Constructor policy is valid.
    bool busy = false;                  ///< Reject factory/diagnostic reentry.
    std::uint64_t serial = 0; ///< Burned for every attempted binding, including failed staging.
    std::uint64_t publication = 0; ///< Monotonic successful owner publication identity.
    const std::uint64_t session;   ///< Unique lifetime identity.
    const std::thread::id owner = std::this_thread::get_id(); ///< Immutable owner thread.
};
} // namespace atlas::ui_content
