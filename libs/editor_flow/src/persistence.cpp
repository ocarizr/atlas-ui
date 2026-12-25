/** @file @brief Separate atomic source/checkpoint writes and explicit recovery decisions. */
#include "owner_scope.hpp"
#include <atlas/diagnostics/services.hpp>
#include <atlas/editor_flow/persistence.hpp>

namespace atlas::editor_flow
{
namespace
{
/// @brief Every host operation is required before any document bytes are acquired.
bool validate_storage(const std::filesystem::path& path, const storage& files)
{
    return !path.empty() && files.read && files.write && files.remove;
}
} // namespace

/// @brief Recovery is a complete XML document beside its source, never a partial edit journal.
std::filesystem::path recovery_path(const std::filesystem::path& source)
{
    auto path = source;
    path += ".atlas-flow-recovery.xml";
    return path;
}

/// @brief Opening never consumes recovery implicitly or overwrites a saved source.
persistence::persistence(std::filesystem::path path, storage files, bool restore,
                         diagnostics::services sinks)
    : path_{std::move(path)}, files_{std::move(files)}, sinks_{std::move(sinks)}
{
    if (!validate_storage(path_, files_))
    {
        return;
    }

    diagnostics::operation_measurement scope{sinks_, {"editor.flow.open", "editor.flow"}};
    const auto checkpoint = files_.read(recovery_path(path_));
    const auto bytes = restore ? checkpoint : files_.read(path_);
    if (!bytes)
    {
        scope.fail();
        return;
    }

    auto source = read_xml({*bytes});
    if (!source)
    {
        scope.fail();
        return;
    }

    edit_ = std::make_unique<session>(std::move(*source), !restore, 64, sinks_);
    pending_ = checkpoint.has_value() && !restore;
    checkpoint_ = restore ? edit_->revision() : 0;
    opened_ = edit_->revision();
}

/// @brief New graph creation does not truncate an existing source or abandoned recovery.
persistence::persistence(std::filesystem::path path, document initial, storage files,
                         diagnostics::services sinks, bool preserve_recovery)
    : path_{std::move(path)}, files_{std::move(files)}, sinks_{std::move(sinks)}
{
    if (!validate_storage(path_, files_))
    {
        return;
    }

    if (files_.read(path_))
    {
        return;
    }

    const auto checkpoint = files_.read(recovery_path(path_));
    if (checkpoint && !preserve_recovery)
    {
        return;
    }

    if (checkpoint)
    {
        pending_ = true;
        if (auto draft = read_xml({*checkpoint}))
        {
            initial.id = draft->id;
        }
        else
        {
            diagnostics::write(sinks_, diagnostics::log_level::warning, "editor.flow",
                               "Malformed orphan recovery preserved for explicit discard");
        }
    }

    edit_ = std::make_unique<session>(std::move(initial), false, 64, sinks_);
    opened_ = edit_->revision();
    created_ = true;
}

/// @brief Persistence remains on the owner that selected the trusted target path.
bool persistence::valid() const
{
    return owner_ == std::this_thread::get_id() && !closed_ && !busy_ && edit_ && edit_->valid();
}

/// @brief Borrow the editor session until explicit close or persistence-owner destruction.
session& persistence::edit()
{
    return valid() ? *edit_ : inactive_;
}

/// @brief Hosts can avoid checkpointing a never-used empty bootstrap without discarding recovery.
bool persistence::pristine_creation() const
{
    if (!valid())
    {
        return false;
    }

    return created_ && !pending_ && edit_->revision() == opened_;
}

/// @brief A malformed checkpoint still remains pending until a restore or discard choice.
bool persistence::recovery_pending() const
{
    if (!valid())
    {
        return false;
    }

    return pending_;
}

/// @brief Avoid calling host storage when the opening checkpoint is still protected.
bool persistence::save_if_resolved()
{
    if (recovery_pending())
    {
        return false;
    }

    return save();
}

/// @brief Source writes always require an explicit recovery decision.
bool persistence::save()
{
    return persist(true);
}

/// @brief Source replacement precedes cleanup; failed cleanup leaves the revision dirty for retry.
bool persistence::write_source()
{
    const auto bytes = write_xml(edit_->current());
    {
        const detail::owner_scope transaction{edit_->busy_};
        if (bytes.empty() || !files_.write(path_, bytes))
        {
            return false;
        }

        if (!files_.remove(recovery_path(path_)))
        {
            return false;
        }
    }

    if (!edit_->mark_saved())
    {
        return false;
    }

    created_ = false;
    checkpoint_ = 0;
    return true;
}

/// @brief A checkpoint may be skipped when the opening revision has not changed.
bool persistence::checkpoint()
{
    return persist(false);
}

/// @brief Never replace unresolved recovery with new edits from a later session.
bool persistence::persist(bool saving)
{
    if (!valid())
    {
        return false;
    }

    const detail::owner_scope guard{busy_};
    const auto operation = saving ? "editor.flow.save" : "editor.flow.checkpoint";
    diagnostics::operation_measurement scope{sinks_, {operation, "editor.flow"}};
    if (pending_)
    {
        if (saving || (edit_->dirty() && edit_->revision() != opened_))
        {
            scope.fail();
            return false;
        }

        return true;
    }

    if (saving)
    {
        if (!write_source())
        {
            scope.fail();
            return false;
        }

        return true;
    }

    if (edit_->dirty() && edit_->revision() != checkpoint_)
    {
        const auto revision = edit_->revision();
        const auto bytes = write_xml(edit_->current());
        const detail::owner_scope transaction{edit_->busy_};
        if (bytes.empty() || !files_.write(recovery_path(path_), bytes))
        {
            scope.fail();
            return false;
        }

        checkpoint_ = revision;
    }
    else if (!edit_->dirty() && checkpoint_)
    {
        const detail::owner_scope transaction{edit_->busy_};
        if (!files_.remove(recovery_path(path_)))
        {
            scope.fail();
            return false;
        }

        checkpoint_ = 0;
    }

    return true;
}

/// @brief Recovery is an undoable authored edit and never a source-file write.
bool persistence::recover()
{
    if (!valid())
    {
        return false;
    }

    const detail::owner_scope guard{busy_};
    diagnostics::operation_measurement scope{sinks_, {"editor.flow.recover", "editor.flow"}};
    std::optional<std::string> bytes;
    {
        const detail::owner_scope transaction{edit_->busy_};
        bytes = files_.read(recovery_path(path_));
    }

    if (!bytes)
    {
        scope.fail();
        return false;
    }

    auto source = read_xml({*bytes});
    if (!source || !edit_->apply(std::move(*source)))
    {
        scope.fail();
        return false;
    }

    checkpoint_ = edit_->revision();
    pending_ = false;
    return true;
}

/// @brief The host must explicitly select this destructive recovery-retirement operation.
bool persistence::discard_recovery()
{
    if (!valid())
    {
        return false;
    }

    const detail::owner_scope guard{busy_};
    const detail::owner_scope transaction{edit_->busy_};
    if (!files_.remove(recovery_path(path_)))
    {
        return false;
    }

    checkpoint_ = 0;
    pending_ = false;
    return true;
}

/// @brief Failed preserve/discard leaves the session open and available for retry.
bool persistence::close(bool discard)
{
    if (!valid())
    {
        return false;
    }

    if (!(discard ? discard_recovery() : checkpoint()))
    {
        return false;
    }

    closed_ = true;
    edit_.reset();
    return true;
}
} // namespace atlas::editor_flow
