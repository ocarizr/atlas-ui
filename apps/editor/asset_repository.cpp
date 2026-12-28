/** @file @brief Bounded catalog views and revision-stamped source preparation. */
#include "asset_repository.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>
#include <limits>

namespace atlas::editor
{
/// @brief Reserve history before any transaction can persist data.
asset_repository::asset_repository(assets::catalog initial, std::shared_ptr<asset_store> storage,
                                   diagnostics::services sinks)
    : current_{std::move(initial)}, storage_{std::move(storage)}, sinks_{std::move(sinks)},
      watermark_{current_.document().next_local}
{
    if (!storage_ || current_.document().records.size() > 1024)
    {
        return;
    }

    undo_.reserve(16);
    redo_.reserve(16);
}

/// @brief No completion callback owns or borrows this repository.
asset_repository::~asset_repository()
{
    if (pending_)
    {
        pending_->read->cancel();
    }
}

/// @brief Borrow an immutable snapshot independently of subsequent edits.
const assets::catalog& asset_repository::snapshot() const noexcept
{
    return current_;
}

/// @brief Case-insensitive ASCII search follows the catalog's portable locator alphabet.
std::vector<asset_row> asset_repository::browse(assets::asset_type type,
                                                std::string_view query) const
{
    if (!valid())
    {
        return {};
    }

    const auto folded = [](std::string text)
    {
        std::ranges::transform(text, text.begin(),
                               [](char c)
                               {
                                   return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a')
                                                               : c;
                               });
        return text;
    };
    const auto search = folded(std::string{query});
    std::vector<asset_row> rows;
    for (const auto& record : current_.document().records)
    {
        if (record.reference.type == type &&
            folded(record.source.path).find(search) != std::string::npos)
        {
            rows.push_back({record, !storage_->exists(record.source)});
        }
    }

    return rows;
}

/// @brief Both explicit dependencies and derived-product bindings prevent dangling deletion.
std::vector<assets::asset_ref> asset_repository::dependents(assets::asset_ref asset) const
{
    if (!current_.try_resolve(asset).has_value())
    {
        return {};
    }

    std::vector<assets::asset_ref> output;
    for (const auto& item : current_.document().records)
    {
        if (std::ranges::find(item.dependencies, asset) != item.dependencies.end() ||
            std::ranges::any_of(item.products,
                                [&](const auto& link)
                                {
                                    return link.target == asset;
                                }))
        {
            output.push_back(item.reference);
        }
    }

    return output;
}

/// @brief Require a catalog-owned identity before changing its locator or importer state.
assets::asset_record* asset_repository::record(assets::catalog_document& draft,
                                               assets::asset_ref ref)
{
    const auto found = std::ranges::find(draft.records, ref, &assets::asset_record::reference);
    if (found == draft.records.end())
    {
        return nullptr;
    }

    return &*found;
}

/// @brief Validate names and reserve the result before any asynchronous acquisition.
bool asset_repository::begin(asset_transfer request)
{
    diagnostics::operation_measurement scope{sinks_, {"editor.assets.prepare", "editor.assets"}};
    if (!valid() || pending_)
    {
        scope.fail();
        return false;
    }

    if (request.target.root != assets::format_type(request.type) &&
        !(project_layout() && request.type == assets::asset_type::script &&
          request.target.root == "application_script"))
    {
        scope.fail();
        return false;
    }

    auto draft = current_.document();
    draft.next_local = watermark_;
    if (request.asset)
    {
        if (request.asset->type != request.type)
        {
            scope.fail();
            return false;
        }

        auto* found = record(draft, *request.asset);
        if (!found)
        {
            scope.fail();
            return false;
        }

        found->source = request.target;
    }
    else
    {
        if (draft.records.size() == 1024)
        {
            scope.fail();
            return false;
        }

        const auto id = assets::try_allocate_id(draft);
        if (!id.has_value())
        {
            scope.fail();
            return false;
        }

        draft.records.push_back({{*id.value_if(), request.type}, request.target});
    }

    if (!assets::try_compile(std::move(draft), sinks_).has_value())
    {
        scope.fail();
        return false;
    }

    const auto target = storage_->locate(request.target);
    if (target.empty() || (request.copy && storage_->exists(request.target)))
    {
        scope.fail();
        return false;
    }

    if (!request.copy)
    {
        request.source = target;
    }

    auto read = storage_->read(request);
    if (!read)
    {
        scope.fail();
        return false;
    }

    pending_.emplace(pending{std::move(request), std::move(read), generation_});
    return true;
}

/// @brief Invalidate delivery before asking storage to cancel.
void asset_repository::cancel()
{
    if (generation_ == std::numeric_limits<std::uint64_t>::max())
    {
        if (pending_)
        {
            pending_->generation = 0;
            pending_->read->cancel();
        }

        return;
    }

    ++generation_;
    if (pending_)
    {
        pending_->read->cancel();
    }
}

/// @brief The owner must collect even a canceled or failed ready result.
bool asset_repository::busy() const noexcept
{
    return pending_.has_value();
}

/// @brief No synchronization with storage beyond atomic progress counters.
import_progress asset_repository::progress() const
{
    return pending_ ? pending_->read->progress() : last_import_;
}

/// @brief Validate complete worker output before persisting a source and its metadata.
bool asset_repository::poll(inspection_issue* issue)
{
    if (issue)
    {
        *issue = inspection_issue::none;
    }

    if (!pending_ || !pending_->read->ready())
    {
        return false;
    }

    last_import_ = progress();
    auto accepted = std::move(*pending_);
    pending_.reset();
    if (accepted.generation != generation_)
    {
        return false;
    }

    diagnostics::operation_measurement scope{sinks_, {"editor.assets.publish", "editor.assets"}};
    auto payload = accepted.read->take();
    if (payload.issue != inspection_issue::none)
    {
        if (issue)
        {
            *issue = payload.issue;
        }

        auto message = "Asset source acquisition failed";
        if (payload.issue == inspection_issue::budget_exhausted)
        {
            message = "Import buffer budget exhausted";
        }
        else if (payload.issue == inspection_issue::write_failed)
        {
            message = "Import staging failed";
        }
        else if (payload.issue == inspection_issue::presentation_mismatch)
        {
            message = "UI presentation kind differs from its catalog type";
        }
        else if (payload.issue == inspection_issue::invalid_view_model)
        {
            message = "Invalid ViewModel definition";
        }
        else if (payload.issue == inspection_issue::invalid_localization)
        {
            message = "Invalid localization collection";
        }

        diagnostics::write(sinks_, diagnostics::log_level::error, "editor.assets", message);
        scope.fail();
        return false;
    }

    auto measured = publish_candidate(accepted, std::move(payload), issue);
    if (!measured)
    {
        scope.fail();
    }

    return measured;
}

/// @brief Stage a complete source revision and roll back copied files on failure.
bool asset_repository::publish_candidate(pending& accepted, asset_payload payload,
                                         inspection_issue* issue)
{
    const auto size = payload.bytes ? payload.bytes->size() : payload.streamed_size;
    if (!size || (!payload.bytes && accepted.request.validate_candidate))
    {
        return false;
    }

    if (payload.digest.size() != 64)
    {
        return false;
    }

    std::ranges::sort(payload.dependencies);
    auto draft = current_.document();
    draft.next_local = watermark_;
    auto ref = accepted.request.asset;
    if (!ref)
    {
        const auto id = assets::try_allocate_id(draft);
        if (!id.has_value())
        {
            return false;
        }

        ref = assets::asset_ref{*id.value_if(), accepted.request.type};
        draft.records.push_back({*ref, accepted.request.target});
    }
    else
    {
        const auto* found = record(draft, *ref);
        if (!found)
        {
            return false;
        }

        const auto& previous = *found;
        if (previous.source_hash != payload.digest || previous.byte_size != size ||
            previous.dependencies != payload.dependencies)
        {
            if (!invalidate(draft, *ref))
            {
                return false;
            }
        }
        else if (!accepted.request.copy && previous.source == accepted.request.target)
        {
            return false;
        }
    }

    if (accepted.request.validate_candidate && !accepted.request.validate_candidate(*payload.bytes))
    {
        if (issue)
        {
            *issue = inspection_issue::invalid_shader;
        }

        return false;
    }

    auto* found = record(draft, *ref);
    if (!found)
    {
        return false;
    }

    auto& item = *found;
    item.source = accepted.request.target;
    item.byte_size = size;
    item.source_hash = std::move(payload.digest);
    item.dependencies = std::move(payload.dependencies);
    if (!assets::try_compile(draft, sinks_).has_value())
    {
        return false;
    }

    if (accepted.generation != generation_ || !accepted.read->verify_source())
    {
        if (issue)
        {
            *issue = inspection_issue::source_changed;
        }

        return false;
    }

    return persist_import(accepted.request, payload, std::move(draft), issue);
}

/// @brief Keep private source ownership through the catalog replacement.
bool asset_repository::persist_import(const asset_transfer& request, const asset_payload& payload,
                                      assets::catalog_document draft, inspection_issue* issue)
{
    if (request.copy)
    {
        const bool created =
            payload.staged ? payload.staged->publish(storage_->locate(request.target))
                           : payload.bytes && storage_->create(request.target, *payload.bytes);
        if (!created)
        {
            if (issue)
            {
                *issue = inspection_issue::write_failed;
            }

            diagnostics::write(sinks_, diagnostics::log_level::error, "editor.assets",
                               "Source publication failed");
            return false;
        }
    }

    if (commit(std::move(draft)))
    {
        if (payload.staged)
        {
            payload.staged->commit();
        }

        return true;
    }

    if (issue)
    {
        *issue = inspection_issue::write_failed;
    }

    diagnostics::write(sinks_, diagnostics::log_level::error, "editor.assets",
                       "Catalog publication failed");
    if (request.copy && !payload.staged && !storage_->rollback(request.target))
    {
        diagnostics::write(sinks_, diagnostics::log_level::error, "editor.assets",
                           "Failed to remove staged source");
    }

    return false;
}
} // namespace atlas::editor
