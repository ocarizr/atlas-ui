/** @file @brief Ready-job image residency inputs for the active Designer document. */
#include "asset_panel.hpp"
#include <algorithm>
#include <set>

namespace atlas::editor
{
/// @brief Publish a new preview packet when a decoded request or source revision changes.
bool asset_panel::poll_document_images(const document_session& document, jobs::job_system& jobs,
                                       const diagnostics::services& sinks)
{
    std::set<assets::asset_ref> desired;
    for (const auto& node : document.document().elements)
    {
        if ((node.texture || node.material) && desired.size() < 16)
        {
            if (const auto texture = document.preview_texture(node.id))
            {
                desired.insert(*texture);
            }
        }
    }

    std::vector<std::pair<assets::asset_ref, std::uint64_t>> revisions;
    const auto records = catalog_records();
    for (const auto ref : desired)
    {
        const auto record = std::ranges::find(records, ref, &assets::asset_record::reference);
        if (record != records.end())
        {
            revisions.emplace_back(ref, record->revision);
        }
    }

    const bool replaced = revisions != document_image_revisions_;
    if (replaced)
    {
        prepare_document_images(std::move(revisions), jobs, sinks);
    }

    if (!document_image_cache_)
    {
        return replaced;
    }

    document_image_cache_->poll();
    auto snapshot = document_image_cache_->snapshot();
    const auto same = std::ranges::equal(document_images_.entries(), snapshot.entries(),
                                         [](const auto& a, const auto& b)
                                         {
                                             return a.key == b.key && a.status == b.status;
                                         });
    if (replaced || !same)
    {
        document_images_ = std::move(snapshot);
        return true;
    }

    return false;
}

/// @brief Admit only authorized and bounded source snapshots to the image cache.
void asset_panel::prepare_document_images(
    std::vector<std::pair<assets::asset_ref, std::uint64_t>> revisions, jobs::job_system& jobs,
    const diagnostics::services& sinks)
{
    document_image_cache_.reset();
    document_image_source_.reset();
    document_image_keys_.clear();
    document_images_ = {};
    document_image_revisions_ = std::move(revisions);
    streaming::asset_catalog routes;
    std::vector<std::pair<assets::asset_ref, streaming::read_request>> requests;
    const auto records = catalog_records();
    constexpr auto max_encoded = 16ULL * 1024 * 1024;
    for (const auto& [ref, revision] : document_image_revisions_)
    {
        const auto record = std::ranges::find(records, ref, &assets::asset_record::reference);
        if (record == records.end())
        {
            continue;
        }

        const streaming::file_snapshot snapshot{repository_.locate(record->source)};
        if (!snapshot.valid() || revision != record->revision || !snapshot.size() ||
            snapshot.size() > max_encoded ||
            (record->byte_size && snapshot.size() != record->byte_size))
        {
            continue;
        }

        auto key = assets::format_id(ref.id);
        routes.emplace(key, snapshot);
        requests.emplace_back(
            ref,
            streaming::read_request{std::move(key), 0, static_cast<std::size_t>(snapshot.size())});
    }

    if (routes.empty())
    {
        return;
    }

    streaming::streamer_limits limits;
    limits.max_read_bytes = max_encoded;
    document_image_source_ = std::make_unique<streaming::asset_streamer>(jobs, std::move(routes),
                                                                         limits, nullptr, sinks);
    if (!document_image_source_->valid())
    {
        document_image_source_.reset();
        return;
    }

    document_image_cache_ = std::make_unique<ui_images::image_cache>(
        *document_image_source_, renderer_content::make_image_decoder());
    for (const auto& [ref, request] : requests)
    {
        const renderer_content::image_limits bounds{1024, 4ULL * 1024 * 1024};
        const auto admitted = document_image_cache_->request(request, bounds);
        if (admitted.has_value())
        {
            document_image_keys_.emplace(ref, *admitted.value_if());
        }
        else
        {
            diagnostics::write(sinks, diagnostics::log_level::warning, "editor.images",
                               "Image cache refused document preview");
        }
    }
}

/// @brief Map ready image keys to the current preview element identities.
void asset_panel::append_document_images(panel_plan& plan, const document_session& document) const
{
    plan.document_pixels = document_images_;
    for (const auto& node : document.document().elements)
    {
        if (!node.texture && !node.material)
        {
            continue;
        }

        const auto source = document.preview_texture(node.id);
        if (!source)
        {
            continue;
        }

        const auto found = document_image_keys_.find(*source);
        if (found != document_image_keys_.end())
        {
            const auto* image = document_images_.find(found->second);
            if (image && image->pixels)
            {
                plan.document_images.push_back(
                    {document.preview_element(node.id), image->key | document_image_key_bit});
            }
        }
    }
}
} // namespace atlas::editor
