/** @file @brief Owner commands and revision-safe localization collection persistence. */
#include "localization_panel.hpp"
#include "asset_files.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace atlas::editor
{
namespace
{
/// @brief Use a stable display name when the source moves to a revision directory.
std::string collection_name(std::string_view path)
{
    return std::string{path.substr(path.find_last_of('/') + 1)};
}
} // namespace

/// @brief Bind the workspace to its project storage and owner job pool.
localization_panel::localization_panel(asset_repository& repository, jobs::job_system& jobs,
                                       diagnostics::services sinks)
    : repository_{repository}, jobs_{jobs}, sinks_{std::move(sinks)}
{
}

/// @brief Borrow an active draft when the outline has one open.
localization_panel::draft* localization_panel::current() noexcept
{
    return drafts_.empty() ? nullptr : &drafts_[active_];
}

/// @brief Read the selected draft from const composition queries.
const localization_panel::draft* localization_panel::current() const noexcept
{
    return drafts_.empty() ? nullptr : &drafts_[active_];
}

/// @brief Show the selected collection name in the shared command strip.
std::string localization_panel::owner() const
{
    return current() ? collection_name(current()->destination) : "Translations";
}

/// @brief Track unsaved edits and collections that lack a catalog identity.
bool localization_panel::dirty() const
{
    return current() && (!current()->source || current()->document.dirty());
}

/// @brief Only publish completed fields.
bool localization_panel::can_save() const
{
    return dirty() && !field_;
}

/// @brief Enable local history when no staged field is active.
bool localization_panel::can_undo() const
{
    return current() && !field_ && current()->document.can_undo();
}

/// @brief Enable forward history when no staged field is active.
bool localization_panel::can_redo() const
{
    return current() && !field_ && current()->document.can_redo();
}

/// @brief Borrow the Localization preview selection without changing its selected cell.
std::optional<localization::resolved_text> localization_panel::inspection_text(std::string_view key)
{
    auto* draft = current();
    if (!draft || !draft->document.authored({draft->document.source().fallback, key}))
    {
        return std::nullopt;
    }

    const auto& locale =
        selection_.locale.empty() ? draft->document.source().fallback : selection_.locale;
    return draft->document.resolve({locale, key}, localization::plural_category::other);
}

/// @brief Validate that the stable collection identity is still registered.
const assets::asset_record& localization_panel::record(assets::asset_ref reference) const
{
    const auto& records = repository_.snapshot().document().records;
    const auto found = std::ranges::find(records, reference, &assets::asset_record::reference);
    if (found == records.end() || found->reference.type != assets::asset_type::localization)
    {
        throw std::invalid_argument("Localization collection is absent from the project catalog");
    }

    return *found;
}

/// @brief Acquire the accepted source without replacing an existing working draft.
void localization_panel::open(assets::asset_ref reference)
{
    const auto found = std::ranges::find(drafts_, std::optional{reference}, &draft::source);
    if (found != drafts_.end())
    {
        active_ = static_cast<std::size_t>(found - drafts_.begin());
    }
    else
    {
        if (drafts_.size() >= 16)
        {
            throw std::length_error("Open collection limit reached");
        }

        const auto& saved = record(reference);
        drafts_.push_back(
            {localization_document{read_registered_source(repository_, saved, jobs_, sinks_)},
             saved.source.path, reference, saved.revision, saved.source.path});
        active_ = drafts_.size() - 1;
    }

    reset_selection();
}

/// @brief Stage a named empty collection and its default source language.
void localization_panel::create(std::string_view name)
{
    if (drafts_.size() >= 16)
    {
        throw std::length_error("Open collection limit reached");
    }

    if (name.size() <= 4 || !name.ends_with(".xml") ||
        name.find_first_of("/\\:*?\"<>|") != name.npos)
    {
        throw std::invalid_argument("Enter a collection filename ending in .xml");
    }

    constexpr auto initial =
        R"(<localization fallback="en"><language tag="en" direction="ltr"/></localization>)";
    drafts_.push_back({localization_document{initial}, std::string{name}, {}, 0, {}});
    active_ = drafts_.size() - 1;
    reset_selection();
}

/// @brief Compare source revisions before atomic catalog publication.
void localization_panel::save()
{
    auto* active = current();
    if (!active || !dirty())
    {
        return;
    }

    if (active->source)
    {
        const auto& accepted = record(*active->source);
        if (accepted.revision != active->revision || accepted.source.path != active->saved_path)
        {
            throw std::logic_error(
                "Source revision changed. Resolve the catalog change before saving.");
        }
    }

    // Prepare this metadata before the catalog commits so no allocation can interrupt
    // checkpointing.
    std::uint64_t revision = 0;
    std::string path;
    const auto ref = save_localization_asset(
        repository_, active->destination, active->document.xml(), active->source,
        [&](assets::asset_ref id, const assets::catalog& candidate, const auto& commit)
        {
            const auto& records = candidate.document().records;
            const auto saved = std::ranges::find(records, id, &assets::asset_record::reference);
            path = saved->source.path;
            revision = saved->revision;
            commit();
        });
    active->source = ref;
    active->revision = revision;
    active->saved_path = std::move(path);
    active->document.mark_saved();
    status_ = "Collection saved";
}

/// @brief Allow a clean draft to accept a newly validated source revision.
void localization_panel::reload()
{
    auto* active = current();
    if (active && active->source)
    {
        const auto& saved = record(*active->source);
        auto path = saved.source.path;
        active->document.replace_source(read_registered_source(repository_, saved, jobs_, sinks_));
        active->saved_path = std::move(path);
        active->revision = saved.revision;
        ensure_visible_ = true;
        status_ = "Source reloaded";
    }
}

/// @brief Clear collection-local filters and focus when changing owners.
void localization_panel::reset_selection()
{
    hidden_.clear();
    search_.begin({});
    missing_only_ = false;
    compact_context_ = false;
    locale_page_ = first_row_ = first_target_ = 0;
    selection_ = {};
    reference_.clear();
    category_ = localization::plural_category::other;
    ensure_visible_ = true;
}

/// @brief Dispatch the current command and preserve fields after rejection.
void localization_panel::execute(std::string_view command)
{
    try
    {
        status_.clear();
        if (field_ && command != "apply" && command != "cancel" && command != "field" &&
            command != "direction-ltr" && command != "direction-rtl")
        {
            status_ = "Apply or cancel the current field first";
        }
        else if (command == "save")
        {
            save();
        }
        else if (command == "undo" && can_undo())
        {
            current()->document.undo();
            ensure_visible_ = true;
        }
        else if (command == "redo" && can_redo())
        {
            current()->document.redo();
            ensure_visible_ = true;
        }
        else if (const auto found = commands_.find(command); found != commands_.end())
        {
            found->second();
        }
    }
    catch (const std::exception& error)
    {
        status_ = error.what();
    }
}

/// @brief Return the pending focus identity at most once.
std::optional<control_action> localization_panel::take_focus()
{
    return std::exchange(focus_, std::nullopt);
}
} // namespace atlas::editor
