# Localization workspace

Open a writable project, then select **Workspace → Localization**. The Collections
outline lists registered localization XML and open drafts. Create a collection or
register an existing table under the project's Localization content root.

The matrix keeps the key and fallback-language source visible while target
languages page horizontally. Use the language controls to hide or show target
columns. Search matches keys and source values. **Missing only** shows keys with
at least one absent translation in the visible target languages. An explicit empty
message remains authored data and does not match that filter.

Click a cell or use arrows while the matrix has focus. Press **Enter** or select
**Edit text** to open the multiline field. **Enter** inserts a line break,
**Ctrl+Enter** applies the field, and **Escape** cancels it. A blank applied field
is intentionally empty. **Mark missing** removes the target message and lets the
runtime resolve its parent or fallback language. The fallback language defines
the key schema. Add keys in the Inspector and choose **Add plural key** for
cardinal forms. Every authored plural requires an **other** form.

The Inspector shows authored text and the resolved value with its actual language
and direction. Form buttons inspect explicit cardinal categories. The context
preview finds accessible name and description keys in the active widget, shapes
the resolved value inside the referenced element, and reports whether it fits its
arranged bounds. Switch widget tabs to inspect another source. The preview leaves
both the widget document and editor chrome untouched.

Save publishes a new catalog revision without replacing previous source bytes.
Undo and redo move through the active collection's draft history independently
of widget history. Reload validates the accepted source and requires a clean
draft. An invalid source, catalog conflict or failed publication preserves the
draft and the last accepted revision. Review states, CSV interchange and
pseudo-localization remain outside the workspace.
