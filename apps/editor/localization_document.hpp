/** @file @brief Draft localization tables, history and isolated runtime resolution. */
#pragma once
#include <atlas/localization/context.hpp>

namespace atlas::editor
{
/// @brief One source collection, independent of the project catalog and the widget document.
class localization_document
{
  public:
    explicit localization_document(std::string_view xml); ///< Open a validated source revision.
    [[nodiscard]] const localization::definition& source() const noexcept; ///< Active draft.
    [[nodiscard]] const localization::language& language(std::string_view locale) const;
    ///< Require a known canonical locale.
    [[nodiscard]] const localization::message* authored(std::string_view locale,
                                                        std::string_view key) const;
    ///< Borrow the raw cell; absence differs from an empty literal or form.
    [[nodiscard]] localization::resolved_text resolve(std::string_view locale, std::string_view key,
                                                      localization::plural_category category);
    ///< Resolve a selected form in a separate runtime context.
    void add_locale(std::string_view locale, localization::text_direction direction);
    ///< Add a canonical locale without inventing translations.
    void add_key(std::string_view key, bool plural); ///< Add to the fallback schema exclusively.
    void edit(std::string_view locale, std::string_view key,
              std::optional<localization::plural_category> form, std::string_view text);
    ///< Replace one raw field; a zero-length value is explicit.
    void clear(std::string_view locale, std::string_view key,
               std::optional<localization::plural_category> form = {});
    ///< Remove a target cell or an optional plural form.
    [[nodiscard]] std::string xml() const; ///< Validate and serialize the draft for publication.
    void replace_source(std::string_view xml); ///< Reject failed or conflicting source reloads.
    void mark_saved() noexcept; ///< Advance the source checkpoint after durable publication.
    [[nodiscard]] bool dirty() const noexcept;    ///< Draft differs from its checkpoint.
    [[nodiscard]] bool can_undo() const noexcept; ///< Earlier authored state is retained.
    [[nodiscard]] bool can_redo() const noexcept; ///< Later authored state is retained.
    void undo(); ///< Restore an earlier draft independently of source publication.
    void redo(); ///< Restore a later draft independently of source publication.

  private:
    /// @brief Validate a complete candidate before changing the working history.
    void commit(localization::definition candidate);
    std::vector<std::shared_ptr<const localization::definition>> history_; ///< Bounded snapshots.
    std::shared_ptr<const localization::definition> saved_; ///< Most recently accepted source.
    std::size_t position_ = 0;                              ///< Active snapshot.
    std::unique_ptr<localization::context> preview_; ///< Independent current-draft resolution.
};
} // namespace atlas::editor
