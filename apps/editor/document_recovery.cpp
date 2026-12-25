/** @file @brief Atomic source saves and recovery checkpoint ownership. */
#include "document_workspace.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
/// @brief Keep dirty state on any persistence or checkpoint-cleanup failure.
bool document_workspace::save()
{
    return active_ && save(selected());
}

/// @brief Resolve conflicts for the whole batch before committing any dirty tab.
bool document_workspace::save_all()
{
    if (std::ranges::any_of(entries_, &entry::recovery_pending))
    {
        return false;
    }

    for (auto& item : entries_)
    {
        if (item.view->dirty() && !save(item))
        {
            return false;
        }
    }

    return true;
}

/// @brief Keep failed writes dirty so a later save can retry them.
bool document_workspace::save(entry& item)
{
    diagnostics::operation_measurement scope{options_.diagnostics,
                                             {"editor.document.save", "editor"}};
    if (!storage_.write(item.path, item.view->document()))
    {
        scope.fail();
        return false;
    }

    if (!storage_.remove(recovery_path(item.path)))
    {
        scope.fail();
        return false;
    }

    item.view->mark_saved();
    item.checkpoint = 0;
    item.recovery_pending = false;
    return true;
}

/// @brief Capture edits before destructive reload, then publish only a valid source.
bool document_workspace::reopen()
{
    if (!active_)
    {
        return false;
    }

    auto& item = selected();
    if (!checkpoint(item))
    {
        return false;
    }

    auto source = storage_.read(item.path);
    if (!source)
    {
        return false;
    }

    if (!item.view->replace(std::move(*source), true))
    {
        return false;
    }

    // A successful reload hands the previous draft to explicit recovery. Its
    // checkpoint no longer belongs to the newly opened clean revision.
    item.recovery_pending = item.recovery_pending || item.checkpoint != 0;
    item.checkpoint = 0;
    item.opened = item.view->revision_id();
    return true;
}

/// @brief Recovery leaves the source untouched and retains a fresh dirty authoring revision.
bool document_workspace::recover()
{
    diagnostics::operation_measurement scope{options_.diagnostics,
                                             {"editor.document.recover", "editor"}};
    if (!active_)
    {
        scope.fail();
        return false;
    }

    auto& item = selected();
    auto source = storage_.read(recovery_path(item.path));
    if (!source)
    {
        scope.fail();
        return false;
    }

    if (!item.view->restore(std::move(*source)))
    {
        scope.fail();
        return false;
    }

    item.checkpoint = item.view->revision_id();
    item.recovery_pending = false;
    return true;
}

/// @brief Checkpoint identities avoid rewriting unchanged edits on each autosave interval.
bool document_workspace::checkpoint(entry& item)
{
    if (item.recovery_pending)
    {
        if (item.view->dirty() && item.view->revision_id() != item.opened)
        {
            return false;
        }

        return true;
    }

    if (item.view->dirty() && item.checkpoint != item.view->revision_id())
    {
        if (!storage_.write(recovery_path(item.path), item.view->document()))
        {
            return false;
        }

        item.checkpoint = item.view->revision_id();
    }
    else if (!item.view->dirty() && item.checkpoint != 0)
    {
        if (!storage_.remove(recovery_path(item.path)))
        {
            return false;
        }

        item.checkpoint = 0;
    }

    return true;
}

/// @brief A partial failure preserves sessions and every previously published checkpoint.
bool document_workspace::checkpoint_all()
{
    diagnostics::operation_measurement scope{options_.diagnostics, {"editor.autosave", "editor"}};
    bool complete = true;
    for (auto& item : entries_)
    {
        if (!checkpoint(item))
        {
            complete = false;
        }
    }

    if (!complete)
    {
        scope.fail();
    }

    return complete;
}
} // namespace atlas::editor
