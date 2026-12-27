/**
 * @file
 * @brief Owner-thread construction of authored viewport UI.
 */
#pragma once
#include <atlas/scripting/domain.hpp>
#include <atlas/streaming/catalog_streamer.hpp>
#include <atlas/ui/palette.hpp>
#include <atlas/ui_content/animation.hpp>
#include <atlas/ui_content/document.hpp>
#include <atlas/ui_content/material.hpp>

namespace atlas::ui_content
{
struct flow_control; ///< Control route supplied by an authored Flow graph.

/// @brief Immutable buffer acquired before a private UI composition.
struct staged_asset
{
    streaming::read_stamp stamp;                         ///< Exact mount and revision.
    std::shared_ptr<const streaming::asset_bytes> bytes; ///< Owned delivery buffer.
};

/// @brief Exact signature emitted by the existing ViewModel factory generator.
using model_factory = std::unique_ptr<mvvm::view_model> (*)(
    const mvvm::runtime_limits&, std::shared_ptr<std::pmr::memory_resource>,
    const diagnostics::services&);

/// @brief Prepared replacement for parsing a ViewModel asset at a specific revision.
struct prepared_model
{
    assets::asset_ref source; ///< Catalog ViewModel identity.
    std::uint64_t revision;   ///< Authored revision compiled into the factory.
    model_factory make;       ///< Construct a fresh instance per named context.
};

/// @brief Revision-checked schema borrowed only during construction.
struct prepared_model_schema
{
    assets::asset_ref source;            ///< Catalog ViewModel identity.
    std::uint64_t revision = 0;          ///< Authored revision represented by the schema.
    const mvvm::schema* value = nullptr; ///< Immutable schema used for independent instances.
};

/// @brief Typed widget descriptor compiled at the exact mounted revision without runtime XML.
struct prepared_widget
{
    assets::asset_ref source;        ///< Widget catalog identity.
    std::uint64_t revision = 0;      ///< Exact authored source revision.
    const document* value = nullptr; ///< Borrowed only while building the private composition.
};

/// @brief Native read-only replacement for one named collection route; capture is copied at build.
struct immutable_collection_source
{
    std::string_view model;                       ///< Document-local model namespace.
    std::string_view collection;                  ///< Resolved collection name.
    const mvvm::collection_view* value = nullptr; ///< Borrow only during construction.
};

/// @brief Explicit startup services borrowed or retained by a composed UI instance.
struct construction
{
    streaming::catalog_streamer& storage; ///< Owner-only bootstrap reads; never call from a job.
    std::span<const prepared_model> factories{};         ///< Optional prepared native models.
    std::shared_ptr<std::pmr::memory_resource> memory{}; ///< Retained host memory resource.
    diagnostics::services diagnostics{};                 ///< Optional logs and CPU profiling.
    streaming::read_options reads{}; ///< Shared priority and cancellation for bootstrap.
    scripting::script_diagnostics_options script_diagnostics{}; ///< Explicit Lua opt-in.
    std::span<const scripting::service_definition> services{};  ///< Host capabilities at startup.
    std::span<const prepared_material> materials{}; ///< Optional prepared authored materials.
    std::span<const prepared_model_schema> model_schemas{}; ///< Optional prepared schemas.
    std::optional<std::span<const staged_asset>> staged{};  ///< When set, all reads must be staged.
    std::span<const flow_control> navigation{};       ///< Optional graph-authored control routes.
    std::function<bool(std::string_view)> navigate{}; ///< Owner-only navigation admission.
    std::function<void(const event_action&)>
        dispatch_event{};                           ///< Optional owner Flow/registry bridge.
    std::shared_ptr<ui::palette_context> palette{}; ///< Owner palette; preview/chrome may differ.
    std::span<const prepared_widget>
        widgets{};                  ///< Optional prepared/native entry template sources.
    generation_limits generation{}; ///< Explicit aggregate entry admission and cleanup budgets.
    std::function<void(const entry_ticket&, const event_action&)>
        dispatch_entry_event{}; ///< Scoped owner bridge.
    std::span<const immutable_collection_source>
        immutable_collections{}; ///< Read-only source captures.
    bool activate_widget_behavior =
        true; ///< Design preview can inspect models without running Lua.
    std::function<void(const animation_event&)> dispatch_animation_event{}; ///< Native cue bridge.
};

/// @brief Acquire an authored UI document through a typed catalog mount.
[[nodiscard]] std::optional<document> load(assets::asset_ref source, const construction& options);

/// @brief Own a tree, input routes, property subscriptions and one shared Lua domain.
class instance
{
  public:
    /// @brief Construct a private candidate; failure leaves any previous instance intact.
    [[nodiscard]] static std::unique_ptr<instance> build(const document& source,
                                                         const construction& options);
    ~instance(); ///< Retire all registrations on the owner without invoking callbacks.
    instance(const instance&) = delete;            ///< A mutable composition has one owner.
    instance& operator=(const instance&) = delete; ///< A mutable composition has one owner.

    /// @brief Return immutable authored presentation defaults.
    [[nodiscard]] presentation_options presentation() const;
    [[nodiscard]] ui::element_handle
    find(std::string_view id) const; ///< Resolve a live authored ID.
    ui::element_handle find(const entry_ticket& entry,
                            std::string_view id) const; ///< Scoped descendant.
    /// @brief Borrow generation state only when this view has generated content.
    [[nodiscard]] generation_session* try_generated() noexcept;
    /// @brief Look up an authored host without exposing an invalid index.
    [[nodiscard]] std::optional<std::size_t> try_generation_host(std::string_view id) const;
    std::uint64_t
    generated_revision() const; ///< Successful publication revision, or zero without generation.
    bool synchronize_generated(
        const std::stop_token& cancellation = {}); ///< Between input/command frames.
    void restore_generated_focus();                ///< After input begin_frame, before routing.
    /// @brief Measure virtual scroll viewports between frames; return whether realization changed.
    bool measure_generated(const ui::layout_snapshot& geometry);
    [[nodiscard]] mvvm::view_model* try_model(const entry_ticket& entry,
                                              std::string_view context); ///< Entry-local model.
    bool write_back(const entry_ticket& entry, std::string_view id, ui::property property,
                    ui::property_value value); ///< Generation-checked item/local reverse demand.
    /// @brief Resolve a live focus handle to a durable ID for reconstructing a view.
    [[nodiscard]] std::string authored_id(ui::element_handle element) const;
    [[nodiscard]] std::optional<assets::asset_ref>
    texture(std::string_view id) const; ///< Image ref.
    std::optional<assets::asset_ref> texture(const entry_ticket& entry,
                                             std::string_view id) const; ///< Scoped image ref.
    std::span<const element> entry_elements(
        const entry_ticket& entry) const; ///< Immutable template metadata for host presentation.
    bool accepts_texture(const entry_ticket& entry, std::string_view id,
                         streaming::read_stamp stamp,
                         const streaming::catalog_streamer& active)
        const; ///< Validate ticket, target asset and exact mount before owner application.
    [[nodiscard]] std::span<const material_shader_source>
    material_shaders() const; ///< Borrow custom source for graphics-coordinator registration.
    /// @brief Test material, template, shader and image dependency stamps against the active mount.
    [[nodiscard]] bool materials_current(const streaming::catalog_streamer& storage) const noexcept;
    /// @brief Borrow a model only when its named context is present.
    [[nodiscard]] mvvm::view_model* try_model(std::string_view context) noexcept;
    [[nodiscard]] ui::element_tree& tree();     ///< Borrow owner-affine UI state.
    [[nodiscard]] ui::input_session& input();   ///< Borrow owner-affine routing.
    [[nodiscard]] scripting::domain& scripts(); ///< Borrow the single UI domain.
    /// @brief Immutable semantic bindings retained for one-time host validation and resolution.
    [[nodiscard]] std::span<const event_action> event_bindings() const;
    bool begin_models(std::uint64_t frame); ///< Begin matching model and Lua frames before input.
    bool synchronize(); ///< Flush models, apply Lua subscription edits and queue property writes.
    void refresh_palette(); ///< Owner paint-only publication, independent of model/input phases.
    /// @brief Replace playback after validating a clip against live targets and binding ownership.
    bool play_animation(animation_clip clip, animation_repeat repeat = animation_repeat::once);
    void stop_animation(); ///< Retire playback and completion, holding already applied values.
    bool advance_animation(animation_time elapsed); ///< Advance time without opening a UI frame.
    bool
    seek_animation(animation_time position); ///< Position the clock without signaling completion.
    [[nodiscard]] std::optional<animation_time> animation_position() const; ///< Current clip time.
    [[nodiscard]] bool take_animation_completion(); ///< Consume the pending one-shot completion.
    /// @brief Queue a dirty sample after other frame producers and before sealing UI commands.
    bool publish_animation();
    /// @brief Start a bounded concurrent clip with optional delay, subrange and composition.
    [[nodiscard]] animation_handle start_animation(animation_clip clip,
                                                   animation_options options = {});
    bool register_animation(std::string name, animation_clip clip); ///< Store a reusable clip.
    [[nodiscard]] animation_handle
    start_named_animation(std::string_view name,
                          animation_options options = {}); ///< Start a registered clip.
    /// @brief Start a reusable clip on one generation-checked widget placement.
    [[nodiscard]] animation_handle start_named_animation(const entry_ticket& entry,
                                                         std::string_view name,
                                                         animation_options options = {});
    /// @brief Start a group transactionally. Sequential entries play once at normal rate.
    [[nodiscard]] std::vector<animation_handle>
    start_animation_group(std::span<const animation_group_entry> group,
                          animation_group_order order = animation_group_order::parallel);
    /// @brief Retarget an exclusive scalar from its last committed pose.
    [[nodiscard]] animation_handle tween_animation(std::string_view element, ui::property field,
                                                   float value, animation_time duration);
    bool pause_animation(animation_handle player, bool paused); ///< Freeze or resume its clock.
    bool reverse_animation(animation_handle player); ///< Change direction without changing pose.
    bool seek_animation(animation_handle player, animation_time position); ///< Scrub silently.
    /// @brief Read the clip clock until the terminal sample is published.
    [[nodiscard]] std::optional<animation_time> animation_position(animation_handle player) const;
    /// @brief Validate a scalar channel and read its current value, including automatic size.
    [[nodiscard]] std::optional<ui::property_value> try_animation_value(std::string_view element,
                                                                        ui::property field);
    bool cancel_animation(animation_handle player); ///< Retire the handle and publish hold/restore.
    bool set_animation_weight(animation_handle player, float weight); ///< Adjust a layer blend.
    /// @brief Subscribe a reusable clip to an MVVM action. Resolve names during registration.
    bool bind_animation_action(animation_action_route route, animation_clip clip,
                               animation_options options = {});
    /// @brief Resolve a group of exclusive numeric channels once. Registration leaves the pose
    /// intact.
    bool register_animation_states(std::string name, std::vector<animation_channel> channels,
                                   std::vector<animation_pose> poses,
                                   animation_transition transition);
    /// @brief Cross-fade to a named pose from the currently committed values.
    bool set_animation_state(animation_state_target target);
    /// @brief Use an authored input or Lua-driven ViewModel action to select a named pose.
    bool bind_animation_state(animation_action_route route, animation_state_target target);
    void set_reduced_motion(bool enabled); ///< Finish finite clips early; freeze decorative loops.
    [[nodiscard]] std::vector<animation_event>
    take_animation_events();          ///< Drain owner notifications.
    bool dispatch_animation_events(); ///< Deliver authored markers in the active owner frame.
    /// @brief Queue the explicit reverse write for an authored two-way binding.
    bool write_back(std::string_view id, ui::property property, ui::property_value value);

  private:
    class impl; ///< Private candidate and the owner of all adapter lifetimes.
    explicit instance(std::unique_ptr<impl> state); ///< Publish a completed composition.
    /// @brief Reuse admission and composition for document and placement playback.
    animation_handle start_scoped_animation(animation_clip clip, animation_options options,
                                            std::optional<entry_ticket> entry);
    std::unique_ptr<impl> impl_; ///< Destroy adapters before tree and models.
};
} // namespace atlas::ui_content
