/** @file @brief Validated draft transactions and parent/fallback preview resolution. */
#include "localization_document.hpp"
#include <algorithm>

namespace atlas::editor
{
namespace
{
using namespace localization;

/// @brief Keep matrix lookup logarithmic in each language's message count.
void sort_keys(definition& tables)
{
    for (auto& table : tables.languages)
    {
        std::ranges::sort(table.messages, {}, &message::key);
    }
}

/// @brief A sorted table retains stable key order during edits.
auto key_position(auto& table, std::string_view key)
{
    return std::ranges::lower_bound(table.messages, key, {}, &message::key);
}

/// @brief Require a table instead of defaulting to the runtime fallback on an authoring command.
auto* table_for(auto& tables, std::string_view locale)
{
    const auto found = std::ranges::find(tables.languages, locale, &language::tag);
    return found == tables.languages.end() ? nullptr : &*found;
}

/// @brief Normalize only the declarations, leaving literal Unicode untouched.
std::shared_ptr<const definition> read_source(std::string_view xml)
{
    auto source = parse_xml(xml);
    if (!source.has_value())
    {
        return {};
    }

    sort_keys(*source.value_if());
    return std::make_shared<const definition>(std::move(*source.value_if()));
}

/// @brief Index of the cardinal form required by every plural message.
constexpr auto other = static_cast<std::size_t>(plural_category::other);
} // namespace

/// @brief Open a validated collection and record its first source checkpoint.
std::optional<localization_document> localization_document::open(std::string_view xml)
{
    auto initial = read_source(xml);
    if (!initial)
    {
        return std::nullopt;
    }

    localization_document document;
    document.history_.push_back(std::move(initial));
    document.mark_saved();
    return document;
}

/// @brief Borrow the current authored snapshot.
const localization::definition& localization_document::source() const noexcept
{
    return *history_[position_];
}

/// @brief Reject unknown table identities during authoring.
const localization::language*
localization_document::language(std::string_view locale) const noexcept
{
    return table_for(source(), locale);
}

/// @brief Find a key in one language without consulting parent or fallback values.
const localization::message* localization_document::authored(localization_cell cell) const
{
    const auto [locale, key] = cell;
    const auto* table = language(locale);
    if (!table)
    {
        return nullptr;
    }

    const auto found = key_position(*table, key);
    return found == table->messages.end() || found->key != key ? nullptr : &*found;
}

/// @brief Use the runtime resolver with an explicit cardinal category for inspection.
localization::catalog_result<localization::resolved_text>
localization_document::resolve(localization_cell cell, localization::plural_category category)
{
    /// @brief Resolved inspector value or localization error.
    using preview_text = catalog_result<resolved_text>;
    if (!preview_)
    {
        auto next =
            context::create(source(),
                            [](std::string_view, double number) noexcept
                            {
                                return plural_result::success(static_cast<plural_category>(number));
                            });
        if (const auto* error = next.error_if())
        {
            return preview_text::failure(*error);
        }

        preview_ = std::move(*next.value_if());
    }

    const auto selected = preview_->select(cell.locale);
    if (const auto* error = selected.error_if())
    {
        return preview_text::failure(*error);
    }

    const auto key = preview_->key(cell.key);
    if (const auto* error = key.error_if())
    {
        return preview_text::failure(*error);
    }

    return preview_->resolve(*key.value_if(), static_cast<double>(category));
}

/// @brief Validate the canonical locale and its direction before adding it to history.
localization_change localization_document::add_locale(std::string_view locale,
                                                      text_direction direction)
{
    auto candidate = source();
    auto tag = normalize_tag(locale);
    if (!tag.has_value())
    {
        return localization_change::failure(localization_issue::invalid_tag);
    }

    candidate.languages.push_back({std::move(*tag.value_if()), direction, {}});
    return commit(std::move(candidate));
}

/// @brief Add a literal or plural declaration to the fallback schema.
localization_change localization_document::add_key(std::string_view key, bool plural)
{
    auto candidate = source();
    message value{std::string{key}, {}};
    (plural ? value.forms[other] : value.text).emplace();
    auto* table = table_for(candidate, candidate.fallback);
    if (!table)
    {
        return localization_change::failure(localization_issue::invalid_table);
    }

    table->messages.insert(key_position(*table, key), std::move(value));
    return commit(std::move(candidate));
}

/// @brief Apply one field atomically and preserve the previous draft on validation failure.
localization_change localization_document::edit(localization_cell cell,
                                                std::optional<plural_category> form,
                                                std::string_view text)
{
    const auto [locale, key] = cell;
    if (!authored({source().fallback, key}))
    {
        return localization_change::failure(localization_issue::unknown_key);
    }

    if (form && *form > plural_category::other)
    {
        return localization_change::failure(localization_issue::invalid_form);
    }

    auto candidate = source();
    const auto found = std::ranges::find(candidate.languages, locale, &localization::language::tag);
    if (found == candidate.languages.end())
    {
        return localization_change::failure(localization_issue::unknown_locale);
    }

    auto& table = *found;
    auto entry = key_position(table, key);
    const bool created = entry == table.messages.end() || entry->key != key;
    if (created)
    {
        if (form && *form != plural_category::other)
        {
            return localization_change::failure(localization_issue::missing_other);
        }

        entry = table.messages.insert(entry, message{std::string{key}, {}});
    }

    auto& field = form ? entry->forms[static_cast<std::size_t>(*form)] : entry->text;
    if (created || field != text)
    {
        field = text;
        return commit(std::move(candidate));
    }

    return localization_change::success();
}

/// @brief Remove a target entry or optional plural form without removing the source key.
localization_change localization_document::clear(localization_cell cell,
                                                 std::optional<plural_category> form)
{
    const auto [locale, key] = cell;
    if (!form && locale == source().fallback)
    {
        return localization_change::failure(localization_issue::source_key);
    }

    if (form && *form > plural_category::other)
    {
        return localization_change::failure(localization_issue::invalid_form);
    }

    auto candidate = source();
    const auto found = std::ranges::find(candidate.languages, locale, &localization::language::tag);
    if (found == candidate.languages.end())
    {
        return localization_change::failure(localization_issue::unknown_locale);
    }

    auto& table = *found;
    const auto entry = key_position(table, key);
    if (entry == table.messages.end() || entry->key != key)
    {
        return localization_change::success();
    }

    if (!form)
    {
        table.messages.erase(entry);
    }
    else
    {
        auto& field = entry->forms[static_cast<std::size_t>(*form)];
        if (!field)
        {
            return localization_change::success();
        }

        field.reset();
    }

    return commit(std::move(candidate));
}

/// @brief Serialize the draft through the shared catalog validator.
localization::catalog_result<std::string> localization_document::xml() const
{
    return write_xml(source());
}

/// @brief Prepare a valid replacement before exchanging clean source history.
localization_change localization_document::replace_source(std::string_view xml)
{
    auto candidate = read_source(xml);
    if (!candidate)
    {
        return localization_change::failure(localization_issue::invalid_table);
    }

    if (dirty())
    {
        return localization_change::failure(localization_issue::dirty);
    }

    history_ = {std::move(candidate)};
    position_ = 0;
    mark_saved();
    preview_.reset();
    return localization_change::success();
}

/// @brief Advance the checkpoint only after the catalog publication succeeds.
void localization_document::mark_saved() noexcept
{
    saved_ = history_[position_];
}

/// @brief Compare the current authored snapshot with the accepted source.
bool localization_document::dirty() const noexcept
{
    return saved_ != history_[position_];
}

/// @brief Report whether an older draft remains available.
bool localization_document::can_undo() const noexcept
{
    return position_ > 0;
}

/// @brief Report whether a newer draft remains available.
bool localization_document::can_redo() const noexcept
{
    return position_ + 1 < history_.size();
}

/// @brief Restore an earlier draft and rebuild preview resolution lazily.
void localization_document::undo()
{
    if (can_undo())
    {
        --position_;
        preview_.reset();
    }
}

/// @brief Restore a later draft and rebuild preview resolution lazily.
void localization_document::redo()
{
    if (can_redo())
    {
        ++position_;
        preview_.reset();
    }
}

/// @brief Reserve history storage and validate the next snapshot before publication.
localization_change localization_document::commit(localization::definition candidate)
{
    if (!write_xml(candidate).has_value())
    {
        return localization_change::failure(localization_issue::invalid_table);
    }

    auto next = std::make_shared<const localization::definition>(std::move(candidate));
    constexpr std::size_t capacity = 16;
    history_.reserve(capacity + 1);
    history_.resize(position_ + 1);
    history_.push_back(std::move(next));
    if (history_.size() > capacity)
    {
        history_.erase(history_.begin());
    }

    position_ = history_.size() - 1;
    preview_.reset();
    return localization_change::success();
}
} // namespace atlas::editor
