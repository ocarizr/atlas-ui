/** @file @brief Validated draft transactions and parent/fallback preview resolution. */
#include "localization_document.hpp"
#include <algorithm>
#include <stdexcept>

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
auto& table_for(auto& tables, std::string_view locale)
{
    const auto found = std::ranges::find(tables.languages, locale, &language::tag);
    if (found == tables.languages.end())
    {
        throw std::invalid_argument("Unknown localization locale: " + std::string{locale});
    }

    return *found;
}

/// @brief Normalize only the declarations, leaving literal Unicode untouched.
std::shared_ptr<const definition> read_source(std::string_view xml)
{
    auto source = parse_xml(xml);
    sort_keys(source);
    return std::make_shared<const definition>(std::move(source));
}

constexpr auto other = static_cast<std::size_t>(plural_category::other);
} // namespace

localization_document::localization_document(std::string_view xml) : history_{read_source(xml)}
{
    mark_saved();
}

const localization::definition& localization_document::source() const noexcept
{
    return *history_[position_];
}

const localization::language& localization_document::language(std::string_view locale) const
{
    return table_for(source(), locale);
}

const localization::message* localization_document::authored(std::string_view locale,
                                                             std::string_view key) const
{
    const auto& table = language(locale);
    const auto found = key_position(table, key);
    return found == table.messages.end() || found->key != key ? nullptr : &*found;
}

localization::resolved_text localization_document::resolve(std::string_view locale,
                                                           std::string_view key,
                                                           localization::plural_category category)
{
    if (!preview_)
    {
        // The Inspector selects a category directly so authors can inspect every form.
        preview_ = std::make_unique<context>(source(),
                                             [](std::string_view, double number)
                                             {
                                                 return static_cast<plural_category>(number);
                                             });
    }

    preview_->select(locale);
    return preview_->resolve(preview_->key(key), static_cast<double>(category));
}

void localization_document::add_locale(std::string_view locale, text_direction direction)
{
    auto candidate = source();
    candidate.languages.push_back({normalize_tag(locale), direction, {}});
    commit(std::move(candidate));
}

void localization_document::add_key(std::string_view key, bool plural)
{
    auto candidate = source();
    message value{std::string{key}, {}};
    (plural ? value.forms[other] : value.text).emplace();
    auto& table = table_for(candidate, candidate.fallback);
    table.messages.insert(key_position(table, key), std::move(value));
    commit(std::move(candidate));
}

void localization_document::edit(std::string_view locale, std::string_view key,
                                 std::optional<plural_category> form, std::string_view text)
{
    const auto* schema = authored(source().fallback, key);
    if (!schema)
    {
        throw std::invalid_argument("Unknown localization key: " + std::string{key});
    }

    auto candidate = source();
    auto& table = table_for(candidate, locale);
    auto entry = key_position(table, key);
    const bool created = entry == table.messages.end() || entry->key != key;
    if (created)
    {
        message value{std::string{key}, {}};
        if (form)
        {
            value.forms[other] = schema->text ? schema->text : schema->forms[other];
        }

        entry = table.messages.insert(entry, std::move(value));
    }

    auto& field = form ? entry->forms.at(static_cast<std::size_t>(*form)) : entry->text;
    if (created || field != text)
    {
        field = text;
        commit(std::move(candidate));
    }
}

void localization_document::clear(std::string_view locale, std::string_view key,
                                  std::optional<plural_category> form)
{
    if (!form && locale == source().fallback)
    {
        throw std::invalid_argument("The source language owns the key");
    }

    auto candidate = source();
    auto& table = table_for(candidate, locale);
    const auto entry = key_position(table, key);
    if (entry == table.messages.end() || entry->key != key)
    {
        return;
    }

    if (!form)
    {
        table.messages.erase(entry);
    }
    else
    {
        auto& field = entry->forms.at(static_cast<std::size_t>(*form));
        if (!field)
        {
            return;
        }

        field.reset();
    }

    commit(std::move(candidate));
}

std::string localization_document::xml() const
{
    return write_xml(source());
}

void localization_document::replace_source(std::string_view xml)
{
    auto candidate = read_source(xml);
    if (dirty())
    {
        throw std::logic_error("Save or undo local changes before reloading the source");
    }

    history_ = {std::move(candidate)};
    position_ = 0;
    mark_saved();
    preview_.reset();
}

void localization_document::mark_saved() noexcept
{
    saved_ = history_[position_];
}

bool localization_document::dirty() const noexcept
{
    return saved_ != history_[position_];
}

bool localization_document::can_undo() const noexcept
{
    return position_ > 0;
}

bool localization_document::can_redo() const noexcept
{
    return position_ + 1 < history_.size();
}

void localization_document::undo()
{
    if (can_undo())
    {
        --position_;
        preview_.reset();
    }
}

void localization_document::redo()
{
    if (can_redo())
    {
        ++position_;
        preview_.reset();
    }
}

void localization_document::commit(localization::definition candidate)
{
    (void)write_xml(candidate);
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
}
} // namespace atlas::editor
