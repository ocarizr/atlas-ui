/** @file @brief Draft localization tables, history and isolated runtime resolution. */
#pragma once
#include <atlas/localization/context.hpp>

namespace atlas::editor
{
/// @brief Address one cell by its table and fallback-owned key.
struct localization_cell
{
    std::string_view locale; ///< Canonical name of the authored table.
    std::string_view key;    ///< Stable case-sensitive schema key.
};

/// @brief Authoring failures leave prior draft history intact.
enum class localization_issue : std::uint8_t
{
    unknown_key,    ///< The source schema does not declare this key.
    unknown_locale, ///< No such translation table.
    invalid_form,   ///< Category lies outside the authored cardinal set.
    missing_other,  ///< A target plural needs its own other form first.
    source_key,     ///< Required source schema entry cannot be removed.
    invalid_table,  ///< Table is not valid for checked XML publication.
    dirty,          ///< Reload conflicts with unsaved work.
    invalid_tag     ///< Source locale is not syntactically valid.
};
using localization_change = result<void, localization_issue>; ///< Checked draft transaction.

/// @brief One source collection, independent of the project catalog and the widget document.
class localization_document
{
  public:
    [[nodiscard]] static std::optional<localization_document>
    open(std::string_view xml); ///< Open a validated source revision.
    [[nodiscard]] const localization::definition& source() const noexcept; ///< Active draft.
    /// @brief Borrow an authored table, or null if the locale is absent.
    [[nodiscard]] const localization::language* language(std::string_view locale) const noexcept;
    /// @brief Borrow the raw cell; absence differs from an empty literal or form.
    [[nodiscard]] const localization::message* authored(localization_cell cell) const;
    /// @brief Resolve a selected form in a separate runtime context.
    [[nodiscard]] localization::catalog_result<localization::resolved_text>
    resolve(localization_cell cell, localization::plural_category category);
    /// @brief Add a canonical locale without inventing translations.
    localization_change add_locale(std::string_view locale, localization::text_direction direction);
    localization_change add_key(std::string_view key,
                                bool plural); ///< Add to the fallback schema exclusively.
    /// @brief Replace one raw field; a zero-length value is explicit.
    localization_change edit(localization_cell cell,
                             std::optional<localization::plural_category> form,
                             std::string_view text);
    /// @brief Remove a target cell or an optional plural form.
    localization_change clear(localization_cell cell,
                              std::optional<localization::plural_category> form = {});
    [[nodiscard]] localization::catalog_result<std::string>
    xml() const; ///< Validate and serialize the draft for publication.
    localization_change
    replace_source(std::string_view xml); ///< Reject failed or conflicting source reloads.
    void mark_saved() noexcept; ///< Advance the source checkpoint after durable publication.
    [[nodiscard]] bool dirty() const noexcept;    ///< Draft differs from its checkpoint.
    [[nodiscard]] bool can_undo() const noexcept; ///< Earlier authored state is retained.
    [[nodiscard]] bool can_redo() const noexcept; ///< Later authored state is retained.
    void undo(); ///< Restore an earlier draft independently of source publication.
    void redo(); ///< Restore a later draft independently of source publication.

  private:
    localization_document() = default; ///< Only expose fully validated drafts.
    /// @brief Validate a complete candidate before changing the working history.
    localization_change commit(localization::definition candidate);
    std::vector<std::shared_ptr<const localization::definition>> history_; ///< Bounded snapshots.
    std::shared_ptr<const localization::definition> saved_; ///< Most recently accepted source.
    std::size_t position_ = 0;                              ///< Active snapshot.
    std::unique_ptr<localization::context> preview_; ///< Independent current-draft resolution.
};
} // namespace atlas::editor
