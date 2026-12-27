/** @file @brief Copy-on-write publication of bounded, already prepared authoring output. */
#include "asset_repository.hpp"
#include <algorithm>
#include <atlas/diagnostics/services.hpp>

namespace atlas::editor
{
/// @brief Validate metadata and reserve history before creating a source owned by this transaction.
std::optional<assets::asset_ref>
asset_repository::write_authored(const assets::source_locator& target, assets::asset_type type,
                                 asset_payload payload, std::optional<assets::asset_ref> asset,
                                 const authored_publication& publish)
{
    diagnostics::operation_measurement scope{sinks_, {"editor.assets.write", "editor.assets"}};
    if (!valid() || pending_)
    {
        scope.fail();
        return {};
    }

    if (!payload.bytes || payload.bytes->size() > std::size_t{16} * 1024 * 1024 ||
        payload.digest.size() != 64 || target.root != assets::format_type(type) ||
        (asset && asset->type != type))
    {
        scope.fail();
        return {};
    }

    auto draft = current_.document();
    draft.next_local = watermark_;
    if (asset)
    {
        if (!record(draft, *asset) || !invalidate(draft, *asset))
        {
            scope.fail();
            return {};
        }
    }
    else
    {
        if (draft.records.size() == 1024)
        {
            scope.fail();
            return {};
        }

        const auto id = assets::try_allocate_id(draft);
        if (!id.has_value())
        {
            scope.fail();
            return {};
        }

        asset = assets::asset_ref{*id.value_if(), type};
        draft.records.push_back({*asset, target});
    }

    std::ranges::sort(payload.dependencies);
    auto* found = record(draft, *asset);
    if (!found)
    {
        scope.fail();
        return {};
    }

    auto& entry = *found;
    entry.source = target;
    entry.source_hash = std::move(payload.digest);
    entry.byte_size = payload.bytes->size();
    entry.dependencies = std::move(payload.dependencies);
    const auto candidate = assets::try_compile(draft, sinks_);
    if (!candidate.has_value() || storage_->locate(target).empty() || storage_->exists(target) ||
        !storage_->create(target, *payload.bytes))
    {
        scope.fail();
        return {};
    }

    bool committed = false;
    bool attempted = false;
    const auto persist = [&]
    {
        if (attempted)
        {
            scope.fail();
            return false;
        }

        attempted = true;
        committed = commit(std::move(draft));
        return committed;
    };
    const bool accepted = publish ? publish(*asset, *candidate.value_if(), persist) : persist();
    if (!committed)
    {
        if (!storage_->rollback(target))
        {
            diagnostics::write(sinks_, diagnostics::log_level::error, "editor.assets",
                               "Failed to remove staged authored source");
        }

        scope.fail();
        return {};
    }

    if (!accepted)
    {
        diagnostics::write(sinks_, diagnostics::log_level::error, "editor.assets",
                           "Dependent rejected an already committed source");
    }

    return asset;
}
} // namespace atlas::editor
