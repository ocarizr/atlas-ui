# Accessibility workspace

Open **Workspace > Accessibility** with a widget document active. The Semantic Tree
shows the nodes the widget preview would expose. The tree follows semantic parents,
so a decorative container can disappear while its meaningful descendants remain.
Select a row or click the preview to inspect the corresponding authored element.
Designer retains the authored hierarchy and its Accessibility Inspector.

The Semantic Inspector's **Overview** shows the selected element's runtime role,
focusability, available actions and state. **Edit semantics** opens the staged
descriptor fields. Names and
descriptions identify authored literals, inferred captions, localization keys and the
locale that supplied the resolved translation where available. To choose the
translation context, open a collection and select a target locale in **Localization**
before returning to **Accessibility**. The workspace uses that preview collection and
the `other` form. Apply commits a validated descriptor to widget history. Rejected
descriptors stay in the Inspector and the last accepted widget remains in use.

**Show overlays** outlines exposed nodes and labels the selected node above the widget.
**Run Checks** lists missing
names on exposed nodes, unresolved name and description keys, a missing keyboard
Tab entry, and explicit focus links to unavailable destinations. Selecting a finding
selects the owning element and displays a correction. Findings with an editable
descriptor field move keyboard focus to that field. Rerun the checks after changes.
The check list is cleared when the document or accepted revision changes.

**Start Walkthrough** opens a private widget preview for navigation. Use Tab,
Shift+Tab and the arrow keys according to the widget's keyboard navigation settings.
Replay buttons send authored semantic gamepad navigation actions through the same
runtime focus router. They require authored action IDs. Escape or **End Walkthrough**
returns to editing. Switching documents, changing the revision, leaving the workspace
or losing window focus also ends the walkthrough. The focus path records the most
recent transitions. The replay uses authored preview data and does not activate controls.

A clean list covers only the checks above in the current preview. Test the rendered
widget with a screen reader, keyboard and controller, including relevant locales,
conditional states and popup paths. Assess contrast, reading order, announcements
and the operation of every supported action in the real runtime.
