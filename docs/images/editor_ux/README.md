# Editor visual references

These selected visual references accompany the [editor UX design](../../editor_ux.md)
and [design validation issue #206](https://github.com/ocarizr/atlas-ui/issues/206).
They define the intended chipped-stone identity and representative workspace composition,
not screenshots of currently implemented functionality or a complete set of screen states.

Use shallow chipped marble edges, restrained ochre selections, smooth editable surfaces
and legible sans-serif labels. Light chrome uses ivory stone and dark text; dark chrome
uses charcoal stone and light text. The authored UI preview retains its independent palette.
The written design owns behavior and validation. Some visual concepts show repeated ribbon
commands. Apply the current
[command placement rules](../../editor_ux_study.md#shared-application-shell) when
using these images as a reference.

## UI Designer: light

![Light Atlas UI Designer with ribbon, typed library and hierarchy, contextual Inspector, Content Browser and animation timeline](ui_designer_light.png)

Layout and property-binding reference for #207, #208, #209 and #102. The selected element
uses a Vertical layout slot; its Inspector has no Canvas anchors or global Z coordinate.
The illustration shows Elements, Alignment and Code groups in Edit. The shared
command strip owns document history in the current ribbon design.
Both UI Designer references show the earlier Layout tab. The current design puts
layout commands in **View**. The bottom **Animations** panel groups all widget
animation authoring and clip preview tools, with the clip list at left and the
timeline at right. [Animations design](../../editor_ux_study.md#animations).

## UI Designer: dark

![Dark chipped-stone Atlas UI Designer with light text and an independently light authored menu preview](ui_designer_dark.png)

The same workspace arrangement and ownership apply in both themes. The light menu inside
the dark editor demonstrates separate project-preview and editor-chrome palette contexts.

## ViewModels and widget Event routes

![ViewModel schema editor showing typed Fields, Event arguments and a route to the whole current widget's Lua handler](viewmodels_light.png)

Reference for #211: declarations, property references and whole-widget settings are distinct.
The image shows a source-opening command in both Workspace and the Inspector.
The contextual Source group owns that command in the current design.
The Event targets the current widget instance's Lua script, not an Image, Panel or nested
widget. Text binding depicts the intended final capability; current adapter limitations
remain explicit in the [behavior study](../../editor_ux_behavior_study.md).

## Material Inspector and asset creation

![Dark Atlas Material Inspector with shader inputs, a UI-quad preview and the Content Browser Add menu](material_inspector_dark.png)

Reference for #209 and #210: Add offers external import, material creation and shader
creation. This image shows an edited shared material with assigned inputs; a newly created
material still starts without user assignments. Named shader inputs illustrate the proposed
metadata contract, not arbitrary parameter reflection already present in the runtime.

## Coverage and delivery

All four references are 1672 by 941 PNGs. The full files are retained here so document
and issue links survive relocation of local working files. They are documentation assets,
not packaged application content; no runtime asset catalog or build target consumes them.

The ribbon's Open widget script and source-opening controls connect to the
[generated project workspace](../../editor_ux_workspace_study.md). That workspace,
PIE restoration, Flow, localization, accessibility, validation failures and small-window
states require their written designs and follow-up implementation; these images do not
provide complete visual coverage of those flows. Retain the [issue map](../../editor_ux.md)
and record design changes and observed usability results in the relevant delivery issue.
