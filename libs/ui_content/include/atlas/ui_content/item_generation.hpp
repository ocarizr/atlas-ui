/**
 * @file
 * @brief Bounded transactional item realization independent of stack/grid geometry.
 */
#pragma once
#include <atlas/mvvm/view_model.hpp>
#include <atlas/ui/subtree_transaction.hpp>
#include <functional>
#include <optional>

namespace atlas::ui_content
{
/// @brief Source count or an authored upper bound determines logical capacity.
enum class generation_capacity : std::uint8_t
{
    dynamic, ///< Display the complete admitted source count.
    fixed    ///< Display at most the authored count, optionally including absent cells.
};
/// @brief Fixed capacity either omits missing records or realizes explicit absent contexts.
enum class empty_cell_policy : std::uint8_t
{
    available,     ///< Display only records available in the source.
    explicit_cells ///< Preserve the fixed logical capacity with explicit absent contexts.
};

/// @brief Explicit outer cell extents; no uniform size is inferred from a shared template.
struct generation_virtualization
{
    float height = 0;           ///< Positive fixed cell height, exclusive with height_field.
    std::string height_field{}; ///< Numeric collection field supplying exact outer cell heights.
    float empty_height = 0;     ///< Absent-cell height; zero inherits a positive fixed height.
    std::size_t overscan = 2;   ///< Extra admitted cells on each edge of a nonempty viewport.
    bool operator==(const generation_virtualization&) const = default; ///< Descriptor equality.
};

/// @brief Last successful logical and realized publication, independent from source-model state.
struct generation_statistics
{
    std::size_t logical = 0;  ///< Logical capacity including explicit absent cells.
    std::size_t first = 0;    ///< First realized logical cell, or zero for an empty window.
    std::size_t realized = 0; ///< Current entry roots, excluding geometry wrappers.
    float offset = 0;         ///< Published vertical logical scroll offset.
    float extent = 0;         ///< Complete vertical logical extent for a virtual host.
};

/// @brief Geometric sizing remains the host panel's responsibility.
struct generation_policy
{
    generation_capacity capacity = generation_capacity::dynamic; ///< Source-sized by default.
    std::size_t count = 0; ///< Required fixed count; zero is valid.
    empty_cell_policy empty = empty_cell_policy::available;    ///< Absent record policy.
    std::optional<generation_virtualization> virtualization{}; ///< Opt into vertical scroll cells.
};

/// @brief Aggregate owner admission includes live entries and transient replacement state.
struct generation_limits
{
    std::size_t max_hosts = 64;              ///< Independent collection subscriptions.
    std::size_t max_cells = 256;             ///< Across all hosts, including explicit empty cells.
    std::size_t max_nodes_per_cell = 32;     ///< Nested nodes including each root.
    std::size_t max_bindings_per_cell = 32;  ///< Input registrations including the default root.
    std::size_t max_resources_per_cell = 32; ///< Retained RAII leases per cell.
    std::size_t max_selected = 256; ///< Logical selections, including temporarily excluded items.
    std::size_t max_local_models = 512;    ///< Includes staged and pending-retirement entry models.
    std::size_t max_events_per_cell = 64;  ///< Authored semantic event routes across one template.
    std::size_t max_logical_cells = 65536; ///< Aggregate logical cells, separate from realization.
};

/// @brief Never use a physical handle alone to validate a delayed item completion.
struct entry_ticket
{
    std::uint64_t session = 0;               ///< Unique generator session lifetime.
    std::size_t host = 0;                    ///< Session-local host identity.
    std::uint64_t generation = 0;            ///< Burned on every attempted new binding.
    std::optional<mvvm::item_handle> item{}; ///< Absent is distinct from an empty field value.
    std::size_t empty_slot = 0;              ///< Meaningful only for absent fixed cells.
    ui::element_handle root{};               ///< Published physical root generation.
    bool operator==(const entry_ticket&) const = default; ///< Complete binding identity.
};

namespace detail
{
struct entry_draft; ///< Private borrowed factory staging state.
}

/// @brief Borrowed only during serial create/refresh; factories must not mutate other owners.
class entry_context
{
  public:
    explicit entry_context(detail::entry_draft& state); ///< Internal staging facade.
    ui::element_tree& tree() const;                     ///< Private unpublished tree.
    ui::input_session& input() const; ///< Configure draft-local navigation and semantic metadata.
    ui::element_handle root() const;  ///< Draft root of this entry only.
    const mvvm::collection_view& source() const;   ///< Immutable candidate capture.
    std::optional<mvvm::item_handle> item() const; ///< Complete present identity or absent state.
    entry_ticket ticket() const; ///< Future publication ticket, invalid until commit.
    void reject() noexcept; ///< Refuse the entire candidate before publishing speculative work.
    void name(std::string id, ui::element_handle target); ///< Create-only scoped descendant name.
    ui::element_handle find(std::string_view id) const;   ///< Resolve a scoped name into the draft.
    void set(ui::element_handle target, ui::property property,
             ui::property_value value); ///< Queue one checked draft-only property write.
    void bind(ui::element_handle target, std::shared_ptr<ui::input_handler> handler,
              ui::interaction_options options = {}); ///< Create-only input registration.
    void retain(std::shared_ptr<void> resource);     ///< Create-only bounded RAII ownership.
    std::shared_ptr<void> resource(std::size_t index) const; ///< Borrow retained entry state.
  private:
    detail::entry_draft& state_; ///< Never retain beyond the current factory invocation.
};

/// @brief Create fresh state once; refresh must only prepare values in the supplied draft.
struct entry_factory
{
    std::function<void(entry_context&)> create{};  ///< Owner-only nested construction and RAII.
    std::function<void(entry_context&)> refresh{}; ///< Pure captured-data to draft-tree update.
};

/// @brief One transaction coordinates every dirty collection host in this UI instance.
class generation_session
{
  public:
    generation_session(ui::element_tree& tree, ui::input_session& input,
                       generation_limits limits = {},
                       std::shared_ptr<std::pmr::memory_resource> memory = {},
                       diagnostics::services destinations = {}); ///< Borrow idle owners.
    ~generation_session(); ///< Unsubscribe and invalidate tickets without user callbacks.
    generation_session(const generation_session&) = delete; ///< One mutable realization owner.
    generation_session& operator=(const generation_session&) = delete; ///< Never alias ownership.
    static constexpr std::size_t invalid_host =
        static_cast<std::size_t>(-1); ///< Host admission failed.
    std::size_t add(ui::element_handle host, std::shared_ptr<mvvm::view_model> model,
                    mvvm::collection_handle collection, entry_factory factory = {},
                    const generation_policy& policy = {}); ///< Compile an observable source route.
    std::size_t add(ui::element_handle host, const mvvm::schema& schema,
                    mvvm::collection_handle collection, const mvvm::collection_view& source,
                    entry_factory factory = {},
                    const generation_policy& policy = {}); ///< Read-only source.
    std::size_t
    mount_widget(ui::element_handle host,
                 entry_factory factory); ///< Mount one isolated widget under an Overlay.
    bool replace(std::size_t host,
                 const mvvm::collection_view& source); ///< Immutable source replacement.
    bool synchronize(
        const std::stop_token& cancellation = {}); ///< Between frames, atomic all-host update.
    bool invalidate(std::size_t host); ///< Mark externally changed entry-local values dirty.
    bool set_viewport(std::size_t host,
                      ui::layout_extent viewport); ///< Inside-padding height before publication.
    generation_statistics statistics(std::size_t host) const;     ///< Last successful admission.
    bool request_focus(std::size_t host, mvvm::item_handle item); ///< Queue logical reveal/focus.
    std::optional<mvvm::item_handle> focused(std::size_t host) const; ///< Logical virtual focus.
    bool configure_navigation(std::size_t host,
                              ui::scroll_navigation_actions actions); ///< Optional semantic IDs.
    std::uint64_t
    revision() const; ///< Successful publication count, unchanged by no-ops or failures.
    std::span<const entry_ticket> entries(std::size_t host) const; ///< Until next publication.
    bool accepts(const entry_ticket& ticket) const; ///< Owner-only full completion validation.
    ui::element_handle find(const entry_ticket& ticket,
                            std::string_view id) const; ///< Scoped lookup.
    bool select(std::size_t host, mvvm::item_handle item,
                bool selected);                                    ///< Bounded logical state.
    bool selected(std::size_t host, mvvm::item_handle item) const; ///< Includes source-only items.
    void restore_focus(); ///< After input begin_frame and before event routing.
  private:
    class impl;                  ///< Aggregate planning, source observers and entry leases.
    std::unique_ptr<impl> impl_; ///< Tree/input must outlive the session and its cleanup.
};
} // namespace atlas::ui_content
