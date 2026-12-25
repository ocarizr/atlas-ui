/** @file @brief Translation outline, frozen matrix, Inspector and contextual preview. */
#pragma once
#include "asset_repository.hpp"
#include "editor_clipboard.hpp"
#include "localization_document.hpp"
#include "panels.hpp"
#include <atlas/input/text_entry.hpp>
#include <map>
#include <set>

namespace atlas::editor
{
/// @brief Own collection drafts independently of the widget and its selection.
class localization_panel
{
  public:
    localization_panel(asset_repository& repository, jobs::job_system& jobs,
                       diagnostics::services sinks); ///< Use the writable project asset origin.
    void append(panel_plan& plan, ui::layout_rect area, document_session& widget,
                ui::layout_engine& layout); ///< Render outline, matrix and focused entry.
    void execute(std::string_view command); ///< Run only an action from the composed frame.
    /// @brief Capture only keyboard commands owned by a field or matrix cell.
    bool route(std::span<const input::event> events, const std::optional<control_action>& focus,
               const editor_clipboard& clipboard, std::vector<input::event>& forwarded);
    std::optional<control_action> take_focus(); ///< Move logical matrix focus after a command.
    std::string owner() const;                  ///< Report the active collection for shared chrome.
    bool dirty() const;                         ///< Report active collection changes.
    bool can_save() const;                      ///< Save applied changes only.
    bool can_undo() const;                      ///< Enable the collection's shared history action.
    bool can_redo() const;                      ///< Enable the collection's shared history action.

    /// @brief Resolve through the explicitly selected collection and locale.
    std::optional<localization::resolved_text> inspection_text(std::string_view key);

  private:
    /// @brief Working collection and its most recently published identity.
    struct draft
    {
        localization_document document;          ///< Validated collection and authoring history.
        std::string destination;                 ///< Name and first authorized destination.
        std::optional<assets::asset_ref> source; ///< Stable catalog identity after first save.
        std::uint64_t revision = 0;              ///< Source revision expected at publication.
        std::string saved_path; ///< Distinguish branched revisions after catalog undo.
    };

    /// @brief Owned focus identity retained across published chrome frames.
    struct cell
    {
        std::string key;    ///< Stable fallback-schema key.
        std::string locale; ///< Authored table identity.
    };

    using operation = std::function<void()>; ///< An action admitted by the composed frame.
    using edit = std::function<bool(std::string_view)>; ///< Validates and applies one field.

    /// @brief Unapplied authoring text and its submission rules.
    struct field
    {
        std::string label;       ///< Current applicable field.
        input::text_entry text;  ///< Private committed Unicode and selection.
        edit apply;              ///< Validate before admitting the field to the collection.
        bool multiline;          ///< Enter inserts LF while Ctrl+Enter applies.
        bool locale_tag = false; ///< Expose direction while adding a language.
    };

    /// @brief Register an action in the current chrome frame.
    void command(panel_plan& plan, ui::layout_rect area, std::string label, std::string id,
                 operation action, bool enabled = true, bool selected = false);
    /// @brief Compose collection selection and return the start of the languages section.
    float collection_outline(panel_plan& plan, ui::layout_rect area);
    /// @brief Show the fixed source language and individually selectable targets.
    void language_outline(panel_plan& plan, ui::layout_rect area);
    void outline(panel_plan& plan, ui::layout_rect area); ///< Collections and target visibility.

    /// @brief Width and capacity of the current matrix viewport.
    struct matrix_page
    {
        float key_width;      ///< Width of the frozen key column.
        std::size_t capacity; ///< Number of rows in the viewport.
        std::size_t targets;  ///< Number of horizontally visible target columns.
    };

    /// @brief Add the frozen columns and the current target page.
    void matrix_rows(panel_plan& plan, ui::layout_rect area, matrix_page page);
    void matrix(panel_plan& plan, ui::layout_rect area); ///< Frozen columns and filtered rows.
    /// @brief Layout the in-progress field and its applicable actions.
    void inspector_field(panel_plan& plan, ui::layout_rect area);
    /// @brief Layout source schema commands and the selected cell.
    void inspector_entry(panel_plan& plan, ui::layout_rect area);
    /// @brief Draw raw, source and resolved values separately.
    void inspector_provenance(panel_plan& plan, ui::layout_rect area);
    void inspector(panel_plan& plan, ui::layout_rect area); ///< Raw field and resolved provenance.
    void context(panel_plan& plan, ui::layout_rect area, document_session& widget,
                 ui::layout_engine& layout); ///< Referenced element and read-only layout sample.
    void open(assets::asset_ref reference); ///< Open an exact source while preserving other drafts.
    bool accept(const localization_change& change); ///< Display a rejected authoring command.
    bool create(std::string_view name); ///< Stage a named collection with a default source locale.
    void save();   ///< Publish durable metadata before moving the saved checkpoint.
    void reload(); ///< Offer the accepted source without destroying working edits on failure.
    /// @brief Borrow accepted metadata until the next owner transaction.
    const assets::asset_record* record(assets::asset_ref reference);
    void reset_selection(); ///< Reset transient matrix controls on collection changes.
    /// @brief Keep the selected row and target locale reachable within the visible pages.
    void refresh_matrix(std::size_t capacity, std::size_t target_capacity);
    bool select(const cell& value);      ///< Synchronize matrix focus and entry Inspector.
    void navigate(input::key direction); ///< Select a neighboring visible cell.
    void begin_edit(); ///< Put the selected raw value into the staged multiline field.
    void begin_field(std::string label, std::string_view value, std::size_t limit, edit apply,
                     bool multiline = false); ///< Start an independently validated field.
    void apply_field(); ///< Keep failed field values available for correction.
    /// @brief Handle caret motion, clipboard and the staged edit's accept/cancel commands.
    bool field_key(input::key key, input::text_entry* text, bool search_focus,
                   const editor_clipboard& clipboard);
    bool keyboard(const input::event& event, bool matrix_focus, bool search_focus, bool field_focus,
                  const editor_clipboard& clipboard); ///< Handle one focused keyboard event.
    /// @brief Choose the field type from the authored cell or fallback schema.
    std::optional<localization::plural_category> selected_form() const;
    const localization::message* selected_message() const; ///< Raw selected cell.
    /// @brief Encode an unambiguous stable focus identity.
    std::string cell_id(localization_cell target) const;
    draft* current() noexcept;             ///< Borrow the active draft.
    const draft* current() const noexcept; ///< Borrow the active draft.

    asset_repository& repository_; ///< Source and durable catalog authority.
    jobs::job_system& jobs_;       ///< Own source acquisitions through the streamer.
    diagnostics::services sinks_;  ///< Optional diagnostics.
    std::vector<draft> drafts_;    ///< Bounded open collections.
    std::size_t active_ = 0;       ///< Current collection.
    std::size_t collection_page_ = 0, locale_page_ = 0; ///< Outline pages.
    std::size_t first_row_ = 0, first_target_ = 0;      ///< Matrix offsets after frozen columns.
    std::map<std::string, operation, std::less<>> commands_; ///< Current frame commands.
    std::set<std::string, std::less<>> hidden_;              ///< Independently hidden targets.
    std::vector<std::string> keys_, columns_; ///< Filtered keyboard row and column order.
    cell selection_;                          ///< Current entry, independent of filtering.
    /// @brief Explicit authored and resolved plural form.
    localization::plural_category category_ = localization::plural_category::other;
    std::optional<field> field_; ///< Unapplied editor value, retained on validation failure.
    input::text_entry search_ =
        input::text_entry::bounded<256>(); ///< Live key and source-text filter.
    std::string status_;                   ///< Collection or validation feedback.
    std::string reference_;                ///< Selected element ID in the current widget.
    std::optional<control_action> focus_;  ///< One-shot logical focus request.
    bool missing_only_ = false, control_ = false, shift_ = false; ///< Local input and view state.
    bool compact_context_ = false; ///< Show context in the Inspector on shorter viewports.
    /// @brief Explicit direction for the pending language.
    localization::text_direction new_direction_ = localization::text_direction::left_to_right;
    bool ensure_visible_ = true; ///< Reveal newly selected rows after filtering/navigation.
};
} // namespace atlas::editor
