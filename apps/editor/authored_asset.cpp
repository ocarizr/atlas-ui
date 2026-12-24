/** @file @brief Copy-on-write publication of bounded, already prepared authoring output. */
#include "asset_repository.hpp"
#include <algorithm>
#include <atlas/diagnostics/instrumentation.hpp>
#include <exception>

namespace atlas::editor
{
/// @brief Validate metadata and reserve history before creating a source owned by this transaction.
assets::asset_ref asset_repository::write_authored(const assets::source_locator& target,
                                                   assets::asset_type type, asset_payload payload,
                                                   std::optional<assets::asset_ref> asset,
                                                   const authored_publication& publish)
{
    const diagnostics::operation_scope scope{sinks_, {"editor.assets.write", "editor.assets"}};
    if (pending_)
    {
        throw std::logic_error("Collect or cancel the pending asset preparation before saving");
    }

    if (!payload.bytes || payload.bytes->size() > std::size_t{16} * 1024 * 1024 ||
        payload.digest.size() != 64 || target.root != assets::format_type(type) ||
        (asset && asset->type != type))
    {
        throw std::invalid_argument("Invalid prepared authoring payload or asset type");
    }

    auto draft = current_.document();
    draft.next_local = watermark_;
    if (asset)
    {
        (void)record(draft, *asset);
        invalidate(draft, *asset);
    }
    else
    {
        if (draft.records.size() == 1024)
        {
            throw std::length_error("Editor asset record capacity exhausted");
        }

        asset = assets::asset_ref{assets::allocate_id(draft), type};
        draft.records.push_back({*asset, target});
    }

    std::ranges::sort(payload.dependencies);
    auto& entry = record(draft, *asset);
    entry.source = target;
    entry.source_hash = std::move(payload.digest);
    entry.byte_size = payload.bytes->size();
    entry.dependencies = std::move(payload.dependencies);
    const auto candidate = assets::catalog::compile(draft, sinks_);
    (void)storage_->locate(target);
    if (storage_->exists(target))
    {
        throw std::invalid_argument("Authored revision destination is occupied");
    }

    storage_->create(target, *payload.bytes);
    bool committed = false;
    const auto persist = [&]
    {
        if (committed)
        {
            throw std::logic_error("Authored source was already published");
        }

        commit(std::move(draft));
        committed = true;
    };
    try
    {
        if (publish)
        {
            publish(*asset, candidate, persist);
        }
        else
        {
            persist();
        }

        if (!committed)
        {
            throw std::logic_error("Dependent edit did not publish its authored source");
        }
    }
    catch (...)
    {
        const auto failure = std::current_exception();
        if (!committed)
        {
            storage_->rollback(target);
        }

        std::rethrow_exception(failure);
    }

    return *asset;
}
} // namespace atlas::editor
