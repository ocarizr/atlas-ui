/** @file @brief Authored widget compilation and entry-local model lifetime coordination. */
#pragma once
#include "model_sources.hpp"
#include "tree_build.hpp"
#include <atlas/ui_mvvm/item_binding.hpp>

namespace atlas::ui_content::detail
{
struct compiled_entry; ///< Immutable host-specific widget and compiled item fields.
struct local_entry;    ///< Per-entry local model state retained through input cleanup.

/// @brief Shared weak observation target remains inert after the owning realization session
/// retires.
struct generation_control
{
    std::shared_ptr<std::pmr::memory_resource> memory; ///< Outlives PMR weak metadata.
    std::shared_ptr<scripting::domain> domain; ///< One interpreter shared with the owning UI.
    std::function<void(const entry_ticket&, std::string_view)> play_animation; ///< Owner bridge.
    generation_session* session = nullptr; ///< Borrow only while active.
    generation_limits limits;              ///< Includes old/new model and entry-state admission.
    diagnostics::services diagnostics;     ///< Shared conversion/script profiling endpoints.
    std::pmr::vector<std::weak_ptr<local_entry>>
        locals;              ///< Live/staged/retiring bounded entry state.
    std::size_t models = 0;  ///< Live plus candidate local models.
    std::uint64_t frame = 0; ///< Current increasing host model frame.
    bool active = true;      ///< Retirement makes weak observers inert.
    generation_control(std::shared_ptr<std::pmr::memory_resource> resource,
                       std::shared_ptr<scripting::domain> scripts, generation_limits policy,
                       diagnostics::services sinks); ///< Reserve aggregate weak-state transport.
};

/// @brief Typed item/presence property precompiled against one source collection.
struct compiled_item_property
{
    std::string node;    ///< Template-local destination ID.
    ui::property target; ///< Property domain validated before any entry construction.
    std::optional<ui_mvvm::item_binding> binding; ///< Empty selects explicit record presence.
};

/// @brief Schema construction is shared; each entry receives independent mutable model columns.
struct entry_model_spec
{
    std::string name;                ///< Widget-local context.
    mvvm::schema schema;             ///< Immutable typed defaults and layout.
    model_factory factory = nullptr; ///< Optional prepared/native instance constructor.
};

/// @brief Resolved entry-local scalar binding; no field-name lookup during refresh.
struct local_property
{
    std::string node;                        ///< Scoped destination ID.
    std::shared_ptr<mvvm::view_model> model; ///< Entry-local source lifetime.
    mvvm::field_handle field;                ///< Compiled once per fresh local model.
    ui::property target;                     ///< Validated scalar destination.
    ui_mvvm::binding_mode mode;              ///< Explicit reverse permission.
};

/// @brief Factory closure owns source descriptors and immutable compiled metadata only.
struct compiled_entry : std::enable_shared_from_this<compiled_entry>
{
    document value;                                 ///< Private copy with resolved material styles.
    std::vector<entry_model_spec> models;           ///< Authored model order.
    std::vector<compiled_item_property> properties; ///< Shared typed item/presence adapters.
    std::map<std::string, std::shared_ptr<const std::string>>
        fonts;                                              ///< Retained font files by authored ID.
    std::vector<std::optional<assets::asset_ref>> textures; ///< Typed image refs by element order.
    std::shared_ptr<generation_control> control; ///< Retained allocator/domain and weak owner gate.
    std::shared_ptr<mvvm::view_model>
        source_model; ///< Mutable source only for explicit owner reverse writes.
    std::shared_ptr<ui::palette_context> palette; ///< Optional compatible semantic palette source.
    std::vector<std::pair<std::optional<ui::palette_slot>, std::optional<ui::palette_slot>>>
        colors; ///< Compiled paint/material tint slots.
    std::function<void(const event_action&)>
        dispatch; ///< Ordinary host routes without item context.
    std::function<void(const entry_ticket&, const event_action&)>
        dispatch_entry;                   ///< Scoped owner bridge.
    std::size_t host = 0;                 ///< Source host identity assigned before factories run.
    bool standalone = false;              ///< Direct widget placement with no collection item.
    bool animate = true;                  ///< Enable authored Action subscriptions at runtime.
    void create(entry_context& context);  ///< Construct fresh nested elements and local models.
    void refresh(entry_context& context); ///< Read immutable item/local values into the draft.
};

/// @brief Quota reservation rolls back when a local model cannot be admitted.
struct generation_model_lease
{
    std::shared_ptr<generation_control> control; ///< Shared owner accounting.
    std::size_t count; ///< Models reserved by this entry, including candidate state.
    generation_model_lease(std::shared_ptr<generation_control> state,
                           std::size_t models); ///< Admit before constructing columns.
    ~generation_model_lease(); ///< Release after local models and subscriptions have retired.
    generation_model_lease(const generation_model_lease&) =
        delete; ///< One reservation owns each charge.
    generation_model_lease&
    operator=(const generation_model_lease&) = delete; ///< Never duplicate quota ownership.
};

/// @brief Entry resources release model subscriptions and all scoped Lua registrations together.
struct local_entry
{
    std::shared_ptr<compiled_entry>
        compiled;                       ///< Keeps source/event data alive through input cleanup.
    bool ready{};                       ///< All local models and subscriptions admitted.
    generation_model_lease reservation; ///< Old and new model columns coexist within this budget.
    entry_ticket ticket;                ///< Binding identity used by scoped event delivery.
    model_map models;                   ///< Independent mutable ViewModels.
    std::vector<local_property> properties; ///< Compiled scalar routes.
    std::vector<std::pair<std::shared_ptr<mvvm::view_model>, mvvm::subscription>>
        subscriptions; ///< RAII observers.
    std::map<std::string, std::string, std::less<>>
        script_contexts;                                       ///< Local-to-physical Lua names.
    std::optional<scripting::instance_handle> widget_behavior; ///< Local animation event owner.
    local_entry(std::shared_ptr<compiled_entry> source,
                entry_ticket binding); ///< Reserve and create local state.
    ~local_entry(); ///< Unsubscribe and retire model/behavior contexts without callbacks.
};

/// @brief Compile and coordinate generation while the ordinary instance owns tree/input/model
/// frames.
class generation_runtime
{
  public:
    generation_runtime(
        ui::element_tree& tree, ui::input_session& input, const document& source,
        const elements& authored, const construction& options, const model_map& models,
        std::shared_ptr<scripting::domain> domain); ///< Resolve all assets at bootstrap.

    /// @brief Check that every entry model compiled before this runtime can be published.
    [[nodiscard]] bool ready() const noexcept
    {
        return ready_;
    }

    ~generation_runtime(); ///< Make weak source/local observers inert before session destruction.
    std::optional<std::size_t> try_host(std::string_view id) const; ///< Probe authored host lookup.
    std::shared_ptr<local_entry>
    local(const entry_ticket& ticket) const; ///< Validate current binding generation.
    bool begin(
        std::uint64_t frame); ///< Open every retained local model in deterministic creation order.
    bool flush(); ///< Dispatch local model notifications before the shared domain synchronizes.
    void invalidate(); ///< Mark all authored hosts dirty for externally changed palette state.
    void bind_animation_player(instance& owner); ///< Connect entry triggers to the shared player.
    bool measure(const ui::layout_snapshot& geometry); ///< Publish inside-padding viewport heights.
    generation_session session; ///< One transaction spans all authored generated hosts.
    std::map<assets::asset_ref, streaming::read_stamp>
        dependencies; ///< Exact template/material/model stamps.
    std::vector<material_shader_source>
        shaders;                      ///< Shared custom shader source for host registration.
    std::vector<event_action> events; ///< One declaration set per host for external preflight.
  private:
    bool ready_ = false; ///< Set only after the first synchronized generation.
    void
    retain_host(std::string_view id, std::size_t host,
                std::shared_ptr<compiled_entry> compiled); ///< Publish stable placement routing.
    bool configure_viewport(const element& host, const document& source, ui::element_handle target,
                            std::size_t id, const construction& options); ///< Own navigation.
    std::vector<std::pair<ui::element_handle, std::size_t>>
        viewports_;                                         ///< Virtual host geometry routes.
    std::map<std::string, std::size_t, std::less<>> hosts_; ///< Authored-to-native source routes.
    std::vector<std::shared_ptr<compiled_entry>>
        templates_; ///< Host-specific compiled item handles.
    std::shared_ptr<generation_control>
        control_; ///< Weak callback transport and local state quotas.
};
} // namespace atlas::ui_content::detail
