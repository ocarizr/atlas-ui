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
    bool route(std::span<const input::event> events, const std::optional<control_action>& focus,
               const editor_clipboard& clipboard, std::vector<input::event>& forwarded);
    ///< Capture only the keyboard commands owned by a field or matrix cell.
    std::optional<control_action> take_focus(); ///< Move logical matrix focus after a command.
    std::string owner() const;                  ///< Report the active collection for shared chrome.
    bool dirty() const;                         ///< Report active collection changes.
    bool can_save() const;                      ///< Save applied changes only.
    bool can_undo() const;                      ///< Enable the collection's shared history action.
    bool can_redo() const;                      ///< Enable the collection's shared history action.

  private:
    struct draft
    {
        localization_document document;          ///< Validated collection and authoring history.
        std::string destination;                 ///< Name and first authorized destination.
        std::optional<assets::asset_ref> source; ///< Stable catalog identity after first save.
        std::uint64_t revision = 0;              ///< Source revision expected at publication.
        std::string saved_path; ///< Distinguish branched revisions after catalog undo.
    };

    struct cell
    {
        std::string key;    ///< Stable fallback-schema key.
        std::string locale; ///< Authored table identity.
    };

    using operation = std::function<void()>;
    using edit = std::function<void(std::string_view)>;

    struct field
    {
        std::string label;       ///< Current applicable field.
        input::text_entry text;  ///< Private committed Unicode and selection.
        edit apply;              ///< Validate before admitting the field to the collection.
        bool multiline;          ///< Enter inserts LF while Ctrl+Enter applies.
        bool locale_tag = false; ///< Expose direction while adding a language.
    };

    void command(panel_plan& plan, ui::layout_rect area, std::string label, std::string id,
                 operation action, bool enabled = true, bool selected = false);
    ///< Register an action in the current chrome frame.
    void outline(panel_plan& plan, ui::layout_rect area);   ///< Collections and target visibility.
    void matrix(panel_plan& plan, ui::layout_rect area);    ///< Frozen columns and filtered rows.
    void inspector(panel_plan& plan, ui::layout_rect area); ///< Raw field and resolved provenance.
    void context(panel_plan& plan, ui::layout_rect area, document_session& widget,
                 ui::layout_engine& layout); ///< Referenced element and read-only layout sample.
    void open(assets::asset_ref reference); ///< Open an exact source while preserving other drafts.
    void create(std::string_view name); ///< Stage a named collection with a default source locale.
    void save();   ///< Publish durable metadata before moving the saved checkpoint.
    void reload(); ///< Offer the accepted source without destroying working edits on failure.
    const assets::asset_record& record(assets::asset_ref reference) const;
    ///< Borrow the accepted metadata until the next owner transaction.
    void reset_selection(); ///< Reset transient matrix controls on collection changes.
    void refresh_matrix(std::size_t capacity, std::size_t target_capacity);
    ///< Keep selected row and target locale reachable within the visible pages.
    bool select(cell value);             ///< Synchronize matrix focus and entry Inspector.
    void navigate(input::key direction); ///< Select a neighboring visible cell.
    void begin_edit(); ///< Put the selected raw value into the staged multiline field.
    void begin_field(std::string label, std::string_view value, std::size_t limit, edit apply,
                     bool multiline = false); ///< Start an independently validated field.
    void apply_field(); ///< Keep failed field values available for correction.
    bool keyboard(const input::event& event, bool matrix_focus, bool search_focus, bool field_focus,
                  const editor_clipboard& clipboard); ///< Handle one focused keyboard event.
    std::optional<localization::plural_category> selected_form() const;
    ///< Choose the field type from the authored cell or fallback schema.
    const localization::message* selected_message() const; ///< Raw selected cell.
    std::string cell_id(std::string_view key, std::string_view locale) const;
    ///< Encode unambiguous stable focus identities.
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
    localization::plural_category category_ = localization::plural_category::other;
    ///< Explicit authored/resolved plural form.
    std::optional<field> field_;    ///< Unapplied editor value, retained on validation failure.
    input::text_entry search_{256}; ///< Live key and source-text filter.
    std::string status_;            ///< Collection or validation feedback.
    std::string reference_;         ///< Selected element ID in the current widget.
    std::optional<control_action> focus_; ///< One-shot logical focus request.
    bool missing_only_ = false, control_ = false, shift_ = false; ///< Local input and view state.
    bool compact_context_ = false; ///< Show context in the Inspector on shorter viewports.
    localization::text_direction new_direction_ = localization::text_direction::left_to_right;
    ///< Explicit choice for the pending language.
    bool ensure_visible_ = true; ///< Reveal newly selected rows after filtering/navigation.
};
} // namespace atlas::editor
