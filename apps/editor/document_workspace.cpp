/** @file @brief Transactional workspace lifecycle and bounded recovery checkpoints. */
#include "document_workspace.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <cwctype>
#include <limits>

namespace atlas::editor
{
/// @brief Snapshot current dirty markers without activating another session.
std::vector<document_tab> document_workspace::tabs() const
{
    std::vector<document_tab> result;
    result.reserve(entries_.size());
    for (const auto& item : entries_)
    {
        result.push_back({item.id, item.path, item.view->dirty()});
    }

    return result;
}

namespace
{
/// @brief Normalize source identity and reserve recovery filenames across backend case policies.
std::filesystem::path normalized_source(std::filesystem::path path)
{
    if (path.empty())
    {
        return {};
    }

    path = path.lexically_normal();
    auto filename = path.filename().wstring();
    std::ranges::transform(filename, filename.begin(),
                           [](wchar_t value)
                           {
                               return static_cast<wchar_t>(std::towlower(value));
                           });
    if (filename.ends_with(L".atlas-recovery.xml"))
    {
        return {};
    }

    return path;
}
} // namespace

/// @brief Append an explicit extension so ordinary UI source remains separately owned.
std::filesystem::path recovery_path(const std::filesystem::path& source)
{
    auto result = source;
    result += ".atlas-recovery.xml";
    return result;
}

/// @brief Each workspace owns its service callbacks and every mutable session.
document_workspace::document_workspace(ui_content::construction options, document_storage storage)
    : options_{std::move(options)}, storage_{std::move(storage)}
{
    entries_.reserve(32);
}

/// @brief Incomplete storage cannot publish any session.
bool document_workspace::valid() const noexcept
{
    return storage_.read && storage_.write && storage_.remove;
}

/// @brief Resolve by durable identity, never by a borrowed vector index.
const document_workspace::entry& document_workspace::selected() const
{
    const auto found = std::ranges::find(entries_, active_, &entry::id);
    return *found;
}

/// @brief Share the same identity check for mutable owner access.
document_workspace::entry& document_workspace::selected()
{
    return const_cast<entry&>(std::as_const(*this).selected());
}

/// @brief Construction failure leaves the old active session intact.
std::uint64_t document_workspace::insert(std::filesystem::path path, ui_content::document source,
                                         bool saved,
                                         std::shared_ptr<streaming::catalog_streamer> assets)
{
    if (entries_.size() == 32 || next_id_ == std::numeric_limits<std::uint64_t>::max())
    {
        return 0;
    }

    auto view = std::make_unique<document_session>(std::move(source), options_, std::move(assets));
    if (!view->valid())
    {
        return 0;
    }

    if (saved)
    {
        view->mark_saved();
    }

    const auto id = next_id_;
    const auto opened = view->revision_id();
    entries_.push_back({id, std::move(path), std::move(view), 0, opened});
    ++next_id_;
    active_ = id;
    return id;
}

/// @brief Existing entries retain history when opened again.
std::uint64_t document_workspace::open(std::filesystem::path path,
                                       std::shared_ptr<streaming::catalog_streamer> assets)
{
    diagnostics::operation_measurement scope{options_.diagnostics,
                                             {"editor.document.open", "editor"}};
    path = normalized_source(std::move(path));
    if (path.empty() || !valid())
    {
        scope.fail();
        return 0;
    }

    const auto found = std::ranges::find_if(entries_,
                                            [&](const auto& item)
                                            {
                                                return owns(item, path);
                                            });
    if (found != entries_.end())
    {
        if (assets)
        {
            if (!found->view->refresh_assets(std::move(assets)))
            {
                scope.fail();
                return 0;
            }
        }

        active_ = found->id;
        return active_;
    }

    auto source = storage_.read(path);
    const bool saved = source.has_value();
    if (!saved && storage_.exists && exists(path).value_or(true))
    {
        scope.fail();
        return 0;
    }

    const auto pending = exists(recovery_path(path));
    if (!pending)
    {
        scope.fail();
        return 0;
    }

    const auto id = insert(std::move(path), source ? std::move(*source) : new_document(), saved,
                           std::move(assets));
    if (id)
    {
        selected().recovery_pending = *pending;
    }

    return id;
}

/// @brief New-document actions never replace another document's edits.
std::uint64_t document_workspace::create(std::filesystem::path path)
{
    path = normalized_source(std::move(path));
    if (path.empty() || !valid())
    {
        return 0;
    }

    if (std::ranges::any_of(entries_,
                            [&](const auto& item)
                            {
                                return owns(item, path);
                            }) ||
        exists(path).value_or(true) || exists(recovery_path(path)).value_or(true))
    {
        return 0;
    }

    return insert(std::move(path), new_document(), false);
}

/// @brief Native adapters can compare case and normalized absolute paths consistently.
bool document_workspace::owns(const entry& item, const std::filesystem::path& path) const
{
    return storage_.same_path ? storage_.same_path(item.path, path) : item.path == path;
}

/// @brief Match persisted source identity through the same policy as the open command.
std::optional<std::uint64_t> document_workspace::open_id(const std::filesystem::path& path) const
{
    const auto found = std::ranges::find_if(entries_,
                                            [&](const auto& item)
                                            {
                                                return owns(item, path);
                                            });
    return found == entries_.end() ? std::nullopt : std::optional{found->id};
}

/// @brief Find a dirty source without activating its document tab.
const ui_content::document* document_workspace::draft_for(const std::filesystem::path& path) const
{
    const auto found = std::ranges::find_if(entries_,
                                            [&](const auto& item)
                                            {
                                                return item.view->dirty() && owns(item, path);
                                            });
    return found == entries_.end() ? nullptr : &found->view->document();
}

/// @brief Backends can probe malformed data without parsing it as a normal document.
std::optional<bool> document_workspace::exists(const std::filesystem::path& path) const
{
    if (storage_.exists)
    {
        return storage_.exists(path);
    }

    return storage_.read(path).has_value();
}

/// @brief Explicit recovery bypasses malformed saved bytes and validates before publication.
std::uint64_t document_workspace::open_recovery(std::filesystem::path path)
{
    path = normalized_source(std::move(path));
    if (path.empty() || !valid())
    {
        return 0;
    }

    if (std::ranges::any_of(entries_,
                            [&](const auto& item)
                            {
                                return owns(item, path);
                            }))
    {
        return 0;
    }

    auto source = storage_.read(recovery_path(path));
    if (!source)
    {
        return 0;
    }

    const auto id = insert(std::move(path), std::move(*source), false);
    if (id)
    {
        selected().checkpoint = selected().view->revision_id();
    }

    return id;
}

/// @brief Reject closed identities without changing the current selection.
bool document_workspace::activate(std::uint64_t id)
{
    if (std::ranges::find(entries_, id, &entry::id) == entries_.end())
    {
        return false;
    }

    active_ = id;
    return true;
}

/// @brief Rotate stable entries without rebuilding their previews.
bool document_workspace::cycle()
{
    const auto found = std::ranges::find(entries_, active_, &entry::id);
    if (found == entries_.end())
    {
        return false;
    }

    const auto next = std::next(found);
    active_ = next == entries_.end() ? entries_.front().id : next->id;
    return true;
}

/// @brief A workspace can remain open after its final document retires.
document_session* document_workspace::try_active() noexcept
{
    return active_ ? selected().view.get() : nullptr;
}

/// @brief Borrow only from the live owner selected by identity.
document_session& document_workspace::active()
{
    return *selected().view;
}

/// @brief Persistent target belongs to its entry, independently of selection or preview handles.
const std::filesystem::path& document_workspace::path() const
{
    return selected().path;
}

/// @brief Zero identifies an empty workspace.
std::uint64_t document_workspace::active_id() const noexcept
{
    return active_;
}

/// @brief Expose the bounded live owner count.
std::size_t document_workspace::size() const noexcept
{
    return entries_.size();
}

/// @brief Expose a prior checkpoint without consuming or replacing its content.
bool document_workspace::recovery_pending() const
{
    return active_ && selected().recovery_pending;
}

/// @brief Complete preservation before releasing authoring, history and runtime state.
bool document_workspace::close(std::uint64_t id, close_policy policy)
{
    const auto found = std::ranges::find(entries_, id, &entry::id);
    if (found == entries_.end())
    {
        return false;
    }

    if (policy == close_policy::preserve)
    {
        if (!checkpoint(*found))
        {
            return false;
        }
    }
    else if (policy == close_policy::discard)
    {
        if (!storage_.remove(recovery_path(found->path)))
        {
            return false;
        }
    }
    else
    {
        return false;
    }

    entries_.erase(found);
    if (active_ == id)
    {
        active_ = entries_.empty() ? 0 : entries_.front().id;
    }

    return true;
}
} // namespace atlas::editor
