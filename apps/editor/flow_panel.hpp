/** @file @brief Atlas Flow graph tool composed from portable authoring and shared editor services.
 */
#pragma once
#include "asset_repository.hpp"
#include "input_adapter.hpp"
#include "panels.hpp"
#include <atlas/editor_flow/canvas.hpp>
#include <atlas/editor_flow/inspector.hpp>
#include <atlas/editor_flow/persistence.hpp>
#include <atlas/editor_flow/preview.hpp>
#include <atlas/input/text_entry.hpp>
#include <map>

namespace atlas::editor
{
/// @brief Graph tool owns transient UI state; persistent graphs remain independently owned.
class flow_panel
{
  public:
    /// @brief Borrow persistent owners; optional identity scope supports deterministic host
    /// fixtures.
    flow_panel(editor_flow::persistence& document, diagnostics::services sinks,
               asset_repository* repository = nullptr,
               std::shared_ptr<std::pmr::memory_resource> memory = {},
               const std::string& identity_scope = {});
    void append(panel_plan& plan, ui::layout_engine& layout, ui::paint_engine& paint,
                const document_session& ui,
                bool show_history = true);                         ///< Render graph and Inspector.
    bool input(std::span<const input::event> events, float scale); ///< Owner input, no native SDK.
    bool execute(const control_action& command, document_session& ui); ///< Apply after callbacks.
    bool checkpoint();          ///< Preserve the graph independently from UI documents.
    void activate(bool active); ///< Cancel any canvas gesture when leaving Flow.
    bool require_preview_palette(const ui::palette& candidate)
        const; ///< Reject incompatible swaps while a preview is active.
    bool bind_preview_palette(std::shared_ptr<ui::palette_context>
                                  colors); ///< Share the project context, never editor chrome.
    /// @brief Retain an immutable typed mount; explicit apply snapshots callable registrations.
    bool bind_preview(const jobs::job_dispatcher& jobs,
                      std::shared_ptr<streaming::catalog_streamer> storage,
                      std::shared_ptr<std::pmr::memory_resource> memory = {});
    bool pump_preview(std::span<const input::event> events, float density,
                      ui::accessibility_frame* accessibility = nullptr,
                      const ui::accessible_text& resolve = {}); ///< Advance even without input.
    bool
    register_module(std::span<const scripting::source_asset> sources,
                    scripting::callable_module entry); ///< Isolated bounded metadata discovery.
    bool visible = false; ///< Explicit graph/normal-UI workspace switch.
    [[nodiscard]] const editor_flow::session& history() const; ///< Explicit graph history owner.

    /// @brief Report whether the host attached preview storage.
    [[nodiscard]] bool has_preview() const noexcept
    {
        return preview_ != nullptr;
    }

    /// @brief Report a pending candidate or installed preview.
    [[nodiscard]] bool preview_active() const
    {
        return preview_ && (preview_->running() || preview_->applying());
    }

    /// @brief Report whether the workspace displays the runtime surface.
    [[nodiscard]] bool showing_preview() const noexcept
    {
        return preview_visible_;
    }

    [[nodiscard]] std::string_view status() const noexcept
    {
        return status_;
    } ///< Last visible operation diagnostic.

    /// @brief Refresh only on explicit apply; each running preview retains its own mount.
    void
    preview_mount_factory(std::function<std::shared_ptr<streaming::catalog_streamer>()> factory)
    {
        preview_mount_ = std::move(factory);
    }

  private:
    void apply_preview(std::string entry = {}); ///< Freeze the draft for the requested target.
    std::function<std::shared_ptr<streaming::catalog_streamer>()>
        preview_mount_;                            ///< Explicit mount snapshot factory.
    bool preview_command(std::string_view action); ///< Explicit apply/restart/cancel/stop/traverse.
    void append_preview(panel_plan& plan); ///< Atlas preview and bounded diagnostics controls.
    /// @brief Read the current runtime observations for the panel.
    [[nodiscard]] std::vector<std::string> preview_observations() const;
    using field_writer = std::function<void(std::string)>; ///< One validated inspector assignment.
    void inspect(std::vector<control>& rows,
                 const document_session& ui); ///< Materialize typed rows.
    void field(std::vector<control>& rows, const std::string& key, std::string title,
               const std::string& value,
               field_writer write); ///< Bind an editable scalar/name field.
    /// @brief Add one inspector command row.
    void button(std::vector<control>& rows, std::string title, std::string command);
    /// @brief Add one validated immediate inspector edit.
    void operation(std::vector<control>& rows, std::string title, const std::string& key,
                   field_writer apply);
    void step_field(int direction);        ///< Adjust the active numeric draft.
    void edit_field(std::string_view key); ///< Start a deferred text edit.
    void commit_field(); ///< Parse/validate before mutation; errors keep the original document.

    /// @brief Offer a root AND expression only for routes without conditions.
    void add_condition_root(std::vector<control>& rows, const std::string& route);
    /// @brief Outgoing ordered AND groups and negation.
    void inspect_conditions(std::vector<control>& rows, const std::string& route);

    /// @brief Validate each edited action argument before updating its binding.
    void set_action_argument(std::size_t i, const std::string& value);

    /// @brief Display the inherited popup policy with individually editable overrides.
    void inspect_popup(std::vector<control>& rows, const ui_content::flow_screen& screen);
    /// @brief Bind supported control events to graph/registry-backed actions.
    void inspect_events(std::vector<control>& rows, const document_session& ui);
    bool command(std::string_view action, document_session& ui); ///< Graph vocabulary.
    bool create_command(std::string_view action,
                        document_session& ui); ///< New nodes/regions/edges.
    /// @brief Search typed assets for the selected node.
    void inspect_asset(std::vector<control>& rows, const ui_content::flow_screen& screen);
    /// @brief Render the region ownership tree and its screens.
    void append_outline(panel_plan& plan, ui::layout_rect area);
    /// @brief Render the collapsible draft and preview observations.
    void append_diagnostics(panel_plan& plan, ui::layout_rect area);
    /// @brief Render graph and preview entry controls.
    void append_toolbar(panel_plan& plan, bool show_history,
                        std::span<const editor_flow::item_ref> selection);
    bool binding_command(std::string_view action,
                         document_session& ui);   ///< Commit UI binding edits.
    bool choice_command(std::string_view action); ///< Bounded typed route/callable choices.
    bool key_input(std::uint32_t key,
                   bool pressed); ///< Deferred inspector text and held modifiers.
    /// @brief Normalize pointer packets and consume graph chrome gestures.
    bool pointer_input(input::event& event, float scale, const std::function<void()>& flush,
                       bool& changed);
    /// @brief Edit an entry and its owning region metadata.
    void inspect_region(std::vector<control>& rows, const std::string& id);
    void inspect_screen(std::vector<control>& rows,
                        const document_session& ui); ///< Typed node fields.
    /// @brief Edit the selected route by its stable ID.
    void inspect_transition(std::vector<control>& rows, const std::string& id);
    /// @brief Edit a route's typed parameter guard.
    void inspect_guard(std::vector<control>& rows, const ui_content::flow_transition& edge);
    /// @brief Leaf context and exact scalar argument controls.
    void inspect_condition_values(std::vector<control>& rows, const std::string& route,
                                  const editor_flow::authored_condition& node,
                                  const std::vector<std::size_t>& path, const std::string& key);
    /// @brief Remove one predicate subtree or the complete outgoing decorator.
    void inspect_condition_remove(std::vector<control>& rows, const std::string& route,
                                  const std::vector<std::size_t>& path, const std::string& key,
                                  const std::string& name);
    editor_flow::persistence& document_; ///< Independent source/checkpoint/history owner.
    editor_flow::workspace tool_;        ///< Persistent-ID editing, selection and view transform.
    editor_flow::canvas canvas_;         ///< Shared Atlas input and painting.
    diagnostics::services sinks_;        ///< Optional logs/profiling.
    asset_repository* repository_;       ///< Current immutable typed catalog snapshot.
    scripting::domain registry_;         ///< Discovery has no application mutation capabilities.
    std::vector<scripting::callable_descriptor> descriptors_; ///< Cached generation metadata.
    std::map<std::string, std::pair<std::string, field_writer>>
        fields_;          ///< Current inspector rows.
    std::string editing_; ///< Active field key, empty outside text entry.
    input::text_entry text_ =
        input::text_entry::bounded<4096>(); ///< Uncommitted bounded Unicode draft.

    void reject(std::string reason)
    {
        diagnostics_open_ = true;
        status_ = std::move(reason);
        diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow", status_);
    } ///< Retain the invalid draft and report the cause.

    std::string status_;              ///< Visible validation/storage error or successful operation.
    std::string region_ = "viewport"; ///< Destination region for node creation.
    std::string asset_query_;         ///< Last committed typed asset filter for the selected node.
    std::string predicate_;           ///< Selected condition descriptor.
    std::size_t page_ = 0;            ///< Bounded inspector page.
    std::size_t outline_page_ = 0;    ///< Bounded region outline page.
    std::vector<editor_flow::item_ref> inspected_; ///< Last contextual selection.
    ui::layout_rect graph_bounds_{};               ///< Current clipped canvas viewport.
    ui::layout_rect context_bounds_{};             ///< Visible graph context menu hit area.
    std::optional<editor_flow::point> context_at_; ///< Logical graph context anchor.
    application::ui_input_batch bridge_{nullptr};  ///< Reused portable physical-input adapter.
    bool extend_ = false;                          ///< Held multiselect modifier (M).
    bool pan_ = false;                             ///< Held explicit pan modifier (Space).
    bool diagnostics_open_ = false;                ///< Collapsible validation and preview status.
    bool control_held_ = false;                    ///< Text selection shortcuts.
    bool operation_open_ = false;                  ///< Explicit edge operation choices.
    bool asset_open_ = false;                      ///< Typed association picker expanded.
    std::shared_ptr<streaming::catalog_streamer>
        preview_storage_;                                       ///< Retained exact catalog mount.
    std::shared_ptr<std::pmr::memory_resource> preview_memory_; ///< Shared project allocator.
    std::shared_ptr<ui::palette_context>
        preview_palette_; ///< Retained through loading and running frames.
    std::unique_ptr<editor_flow::preview> preview_; ///< Independent running snapshot.
    std::vector<scripting::source_asset>
        preview_sources_; ///< Latest explicitly discovered sources.
    std::vector<scripting::callable_module> preview_modules_; ///< Frozen on apply, not per frame.
    std::vector<ui::paint_quad> preview_quads_;               ///< Last immutable CPU presentation.
    ui::layout_rect preview_bounds_{}; ///< Actual clipped logical panel area.
    bool preview_visible_ = false;     ///< Explicit graph versus isolated runtime view.
    std::chrono::steady_clock::time_point preview_tick_{}; ///< Host-owned monotonic frame clock.
    std::size_t preview_route_ = 0;                        ///< Bounded diagnostic route selector.
    ui_content::event_action binding_{}; ///< Uncommitted UI event/action inspector state.
};
} // namespace atlas::editor
