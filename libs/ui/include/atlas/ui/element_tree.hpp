/**
 * @file
 * @brief Session-owned element hierarchy and transactional requested-property state.
 */
#pragma once
#include <atlas/ui/element_snapshot.hpp>
#include <atlas/ui/layout_snapshot.hpp>

namespace atlas::ui
{
namespace detail
{
class tree_edit; ///< Private bounded staging helper.
} // namespace detail

/// @brief Fixed live-element capacity and the single producer's per-frame command budgets.
struct tree_limits
{
    std::uint32_t max_elements = 4096; ///< Supported range is 1..65536; includes every root.
    command_limits commands{};         ///< Independent raw-write, batch and warning budgets.
};

/// @brief Owner-affine EnTT-backed state; workers consume immutable snapshots, not this tree.
class element_tree
{
  public:
    explicit element_tree(tree_limits limits = {},
                          std::shared_ptr<std::pmr::memory_resource> memory = {},
                          diagnostics::services destinations = {}); ///< Reserve structural scratch.
    ~element_tree(); ///< Destroy on the creating thread, after stopping all borrowers.
    element_tree(const element_tree&) = delete;            ///< A mutable session has one owner.
    element_tree& operator=(const element_tree&) = delete; ///< Sessions cannot be aliased by copy.
    element_handle create(element_handle parent = {}); ///< Append a child or an independent root.
    void remove(element_handle target); ///< Remove the complete subtree; invalidate generations.
    void reparent(element_handle target, element_handle parent = {}); ///< Reject cycles atomically.
    bool contains(element_handle target) const; ///< Foreign/stale/invalid handles return false.
    std::size_t size() const;                   ///< Live elements across all roots.
    element_handle parent(element_handle target) const;       ///< Empty handle for a root.
    element_handle first_child(element_handle target) const;  ///< Empty when no children exist.
    element_handle next_sibling(element_handle target) const; ///< Stable insertion-order traversal.
    requested_properties requested(element_handle target) const; ///< Pending writes are invisible.
    std::string_view text(element_handle target) const; ///< Borrow until the next text write.
    invalidation dirty(element_handle target) const;    ///< Read local accumulated work flags.
    void acknowledge(element_handle target); ///< Clear only this live element's work flags.
    command_buffer& commands(); ///< Sole session-bound stream; reference cannot outlive the tree.
    void apply(const command_batch& batch); ///< Ordered, all-or-nothing scalar state publication.
    element_snapshot
    snapshot() const; ///< Copy committed values and links; never clears dirty flags.
    void set_layout(element_handle target,
                    const layout_style& style);       ///< Validate before changing inputs.
    layout_style layout(element_handle target) const; ///< Committed parameters by value.
    void set_panel(element_handle target,
                   const panel_layout& panel); ///< Validate policy and child slots atomically.
    panel_layout panel(element_handle target) const; ///< Typed container policy by value.
    void set_canvas_slot(element_handle target,
                         const canvas_slot& slot); ///< Require a canvas parent.
    void reset_canvas_slot(element_handle target); ///< Restore implicit default placement.
    std::optional<canvas_slot>
    canvas_slot_for(element_handle target) const; ///< Empty outside a canvas relationship.
    void set_stack_slot(element_handle target,
                        const stack_slot& slot);  ///< Validate parent, order and weights.
    void reset_stack_slot(element_handle target); ///< Restore default parent-owned metadata.
    void set_grid_slot(element_handle target,
                       const grid_slot& slot);   ///< Validate a grid relationship.
    void reset_grid_slot(element_handle target); ///< Restore stable automatic grid placement.
    std::optional<grid_slot> grid_slot_for(element_handle target) const; ///< Empty outside a grid.
    std::optional<stack_slot>
    stack_slot_for(element_handle target) const; ///< Empty outside stack relationships.
    /// @brief Validate sibling scope, axis conflicts and acyclicity before changing state.
    void set_boundaries(element_handle target, const layout_boundaries& boundaries);
    void reset_boundaries(element_handle target); ///< Remove both dependencies atomically.
    layout_boundaries boundaries(element_handle target) const; ///< Empty when no overrides exist.
    void set_visual(element_handle target,
                    visual_style visual);             ///< Paint-only general transform origin.
    visual_style visual(element_handle target) const; ///< Return committed metadata by value.
    void set_paint(element_handle target, const paint_style& style); ///< Validate paint-only state.
    paint_style paint(element_handle target) const; ///< Return sparse metadata or its defaults.
    void set_material(element_handle target,
                      const material_style& value);                      ///< Copy resolved values.
    std::optional<material_style> material(element_handle target) const; ///< Read instance values.
    void set_viewport(layout_rect viewport); ///< Changed bounds invalidate all computed geometry.
    void set_scrollbar(element_handle target,
                       const scrollbar_style& style); ///< Validate a sparse chrome link.
    void reset_scrollbar(element_handle target); ///< Remove only the chrome behavior and thumb.
    void publish_layout(const layout_snapshot& result); ///< Atomically reject old/foreign inputs.
    std::optional<layout_geometry>
    computed(element_handle target) const; ///< Empty until current geometry is published.
  private:
    friend class detail::tree_edit; ///< Atomic bounded list publication, never a public registry
                                    ///< API.
    class impl; ///< Registry, hierarchy links, generation slots and diagnostic guards.
    std::unique_ptr<impl> impl_; ///< Keeps private EnTT/native-free implementation out of headers.
};
} // namespace atlas::ui
