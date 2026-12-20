# Localization workspace

Open a writable project, then select **Workspace → Localization**. The Collections
outline lists registered localization XML and open drafts. Create a collection or
register an existing table under the project's Localization content root.

The matrix keeps the key and fallback-language source visible while target
languages page horizontally. Use the language controls to hide or show target
columns. **Ctrl+F** focuses search, which matches keys and source values. **Missing only** shows keys with
at least one absent translation in the visible target languages. An explicit empty
message remains authored data and does not match that filter.

Click a cell or use arrows while the matrix has focus. Press **Enter** or select
**Edit text** to open the multiline field. **Enter** inserts a line break,
**Ctrl+Enter** applies the field, and **Escape** cancels it. A blank applied field
is intentionally empty. **Mark missing** removes the target message and lets the
runtime resolve its parent or fallback language. The fallback language defines
the key schema. Add keys in the Inspector and choose **Add plural key** for
cardinal forms. Author a target's **other** form before adding optional forms.
Missing plural entries continue to resolve through the runtime fallback until
the target has its own **other** value.

The Inspector shows authored text and the resolved value with its actual language
and direction. Form buttons inspect explicit cardinal categories. The context
preview finds accessible name and description keys in the active widget, shapes
the resolved value inside the referenced element, and reports whether it fits its
arranged bounds. In a short window, choose **Context** beside **Entry**. Switch
widget tabs to inspect another source. The preview leaves
both the widget document and editor chrome untouched. Set the key in the
widget's **Accessibility** Inspector to reference its accessible name or
description. Visual captions still use the widget's literal text. Native
composition can use the [localized label API](localization.md#ui-integration)
to resolve and render visible text in a host.

Save publishes a new catalog revision without replacing previous source bytes.
Undo and redo move through the active collection's draft history independently
of widget history. Reload validates the accepted source and requires a clean
draft. An invalid source, catalog conflict or failed publication preserves the
draft and the last accepted revision. Review states, CSV interchange and
pseudo-localization remain outside the workspace.

## Visual review

The native walkthrough used the shared light and dark references and a test
collection with seven target locales, including Arabic with a parent locale,
Japanese, and a long German translation. At the initial 960 by 540 client size,
the Inspector now keeps context one tab away. The maximized view shows the
matrix and context preview together. The walk-through covered these paths:

| Goal | Actions from the workspace |
| --- | --- |
| Open a table | Select one collection |
| Find a missing translation | Focus search, enter a key, turn on **Missing only**, and select a cell |
| Edit a selected cell | Enter, type the value, Ctrl+Enter, and Ctrl+S to publish |
| Inspect fallback for a referenced element | Select the cell, read **Resolved**, and open **Context** in a short window |

Checkboxes carry locale visibility without using the selected cell's ochre
highlight. Long cell labels show an ellipsis and keep the original value
available in the Inspector. The context sample chooses caption color using
the nearest opaque solid widget fill in both themes. This walkthrough records
interaction steps and observed layout behavior from a single reviewer.
