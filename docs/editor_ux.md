# Editor UX design reference

This is the implementation design baseline for the editor UX work tracked in
[#206](https://github.com/ocarizr/atlas-ui/issues/206), under the
[editor delivery tracker](https://github.com/ocarizr/atlas-ui/issues/28).
The studies define intended behavior, not already implemented capabilities.
The current editor contract remains in [Atlas Editor](editor.md).

Implementation issues and PRs must reference the relevant design section, preserve
its ownership and failure contracts, and document intentional design changes in the
same review. Closed bootstrap/runtime issues establish reusable foundations; they do
not establish that this UX has been delivered. Priorities, dependencies and completion
state belong to GitHub issues rather than a second versioned backlog.

## Design documents

| Design | Required behavior |
| --- | --- |
| [Layout and authoring](editor_ux_study.md) | Ribbon/workspaces, typed library/hierarchy, contextual Inspector, assets, animations, Flow, localization and accessibility. |
| [Behavior and PIE](editor_ux_behavior_study.md) | ViewModel editing, property bindings, widget-owned Lua event routes and restoration after runtime testing. |
| [Materials and source editing](editor_ux_material_study.md) | Add menu, material Inspector, HLSL templates, VS Code opening and source refresh. |
| [Project workspace and debugging](editor_ux_workspace_study.md) | Shared Lua/HLSL workspace, generated configuration, PIE/development-package debugging and source mapping. |

## Visual references

The [versioned visual gallery](images/editor_ux/README.md) complements the design with
the selected chipped-stone appearance and representative layouts.

| Reference | Design focus |
| --- | --- |
| [UI Designer: light](images/editor_ux/ui_designer_light.png) | Ribbon, typed element library/hierarchy, contextual Inspector and split bottom dock. |
| [UI Designer: dark](images/editor_ux/ui_designer_dark.png) | Dark stone, light text and independent project-preview palette. |
| [ViewModels and widget Events](images/editor_ux/viewmodels_light.png) | Typed declarations, property references and whole-widget Lua routes. |
| [Material Inspector and Add menu](images/editor_ux/material_inspector_dark.png) | Shader inputs, material preview and explicit creation/import choices. |

Use these images for composition and visual identity, and the written designs for
behavior, ownership and failures. They depict intended functionality, not evidence
that the current editor implements it or that every workspace/state has been illustrated.
The [ribbon tab and group inventory](editor_ux_study.md#ribbon-tabs-and-command-groups)
provides the command placement for concepts that are still to be drawn.

## Implementation coverage

| Capability | Delivery issue | Design section |
| --- | --- | --- |
| Shared ribbon, direct workspaces and persistent docks | [#207](https://github.com/ocarizr/atlas-ui/issues/207) | [Shared shell](editor_ux_study.md#shared-application-shell) |
| Typed hierarchy, insertion and parent-context Inspector | [#208](https://github.com/ocarizr/atlas-ui/issues/208) | [UI Designer](editor_ux_study.md#ui-designer-layout) |
| Folder browsing, filters/search and Add menu | [#209](https://github.com/ocarizr/atlas-ui/issues/209) | [Content Browser](editor_ux_study.md#content-browser) |
| Material Inspector, shader creation and source opening | [#210](https://github.com/ocarizr/atlas-ui/issues/210) | [Material/source workflow](editor_ux_material_study.md) |
| ViewModels, bindings and whole-widget Lua event routes | [#211](https://github.com/ocarizr/atlas-ui/issues/211) | [Behavior authoring](editor_ux_behavior_study.md#viewmodels-workspace-and-panel) |
| Graph interaction, route identity and contextual Flow editing | [#212](https://github.com/ocarizr/atlas-ui/issues/212) | [Flow workspace](editor_ux_study.md#flow-workspace) |
| Localization matrix, plurals, fallback and contextual preview | [#213](https://github.com/ocarizr/atlas-ui/issues/213) | [Localization workspace](editor_ux_study.md#localization-workspace) |
| Semantic inspection, findings and navigation walkthrough | [#214](https://github.com/ocarizr/atlas-ui/issues/214) | [Accessibility workspace](editor_ux_study.md#accessibility-workspace) |
| Animation timeline and widget-owned animation lists | [#102](https://github.com/ocarizr/atlas-ui/issues/102) | [Animations](editor_ux_study.md#animations) |
| Isolated PIE, draft snapshots, recovery and debugger lifecycle | [#91](https://github.com/ocarizr/atlas-ui/issues/91) | [PIE controls and restoration](editor_ux_behavior_study.md#play-in-editor-controls-and-start-targets) |
| Generated project workspace and local development debug profiles | [#105](https://github.com/ocarizr/atlas-ui/issues/105) | [Workspace generation](editor_ux_workspace_study.md) |
| Diagnostics and resolution/DPI tooling | [#93](https://github.com/ocarizr/atlas-ui/issues/93) | [Shared shell](editor_ux_study.md#shared-application-shell) |

Related existing owners retain their scope: [#140](https://github.com/ocarizr/atlas-ui/issues/140)
defines project/source roots, [#167](https://github.com/ocarizr/atlas-ui/issues/167)
owns large-asset import, [#89](https://github.com/ocarizr/atlas-ui/issues/89) and
[#90](https://github.com/ocarizr/atlas-ui/issues/90) own preview protocol/transport,
and [#81](https://github.com/ocarizr/atlas-ui/issues/81) owns representative UI readiness.
Reuse these issues rather than creating competing implementations. Packaging work
remains with the existing content/bundle issues; a workspace profile cannot supply
missing package or debugger capabilities.

## Decisions and validation still required

The documented direction is sufficiently concrete to scope implementation, but these
items require explicit decisions or observed validation in their delivery issues:

- Migrate existing sibling layers without changing old documents silently; reconcile
  layout order and hierarchy-based paint order.
- Keep rectangle Bounds distinct from four-corner deformation, which is not an approved
  equivalent editing mode or an existing renderer capability.
- Resolve type-root versus mixed-folder browser behavior before allowing cross-root writes.
- Define persistent widget-level script ownership, typed Event route discovery and shader
  input metadata; preserve existing element/script and fixed material ABI contracts.
- Define coherent draft dependencies, preview-process control and source identity mapping;
  preserve pre-PIE unsaved work and keep Stop responsive during a Lua breakpoint.
- Review remaining interaction details through representative tasks: clipboard/duplicate,
  multi-selection, text/IME input, history ownership, document close/recovery, missing
  assets, import progress, failed shader compilation and stale preview recovery.
- Validate keyboard-only authoring, editor accessibility, DPI/window sizes, long text and
  RTL preview. Distinguish the editor's accessibility from tools that inspect authored UI.

No live Atlas walkthrough, complete clickable prototype or formative user study has
validated this full design. The visual references cover selected final-design states;
the earlier interactive illustration covers only an initial subset. Neither is a
production acceptance artifact. Record representative task outcomes and
unresolved findings in #206; do not close it merely because documentation is merged.

For production changes, use failing tests first, validate actual affected consumers and
report real Windows/ASan/analysis results. Test failure/cancellation/cleanup and forbidden
side effects as well as successful authoring. Preserve the architecture's streamer
foundation and job-system UI-readiness prerequisites. External project scaffolding
continues to follow editor-first validation; the design does not bypass those gates.
