/** @file @brief Capture the selected authored snapshot and prepare typed viewport content. */
#include "../content/commands.hpp"
#include "../content/generation.hpp"
#include "incremental.hpp"
#include "project_assets.hpp"
#include <algorithm>
#include <atlas/jobs/execution.hpp>
#include <atlas/mvvm_content/document.hpp>
#include <atlas/mvvm_content/prepared.hpp>
#include <atlas/ui_content/material.hpp>
#include <atlas/ui_content/palette.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <iostream>
#include <set>

namespace atlas::content_tools
{
namespace
{
/// @brief Preserve catalog metadata while retaining only the selected dependency and product graph.
assets::catalog select(const assets::catalog& catalog, std::span<const assets::asset_ref> roots)
{
    const std::set unique(roots.begin(), roots.end());
    if (unique.size() != roots.size())
    {
        throw std::invalid_argument("Duplicate cook root");
    }

    const auto& source = catalog.document();
    assets::catalog_document selected{source.space, source.next_local};
    std::set<assets::asset_ref> seen;
    std::vector<assets::asset_ref> pending(roots.begin(), roots.end());
    while (!pending.empty())
    {
        const auto reference = pending.back();
        pending.pop_back();
        if (!seen.insert(reference).second)
        {
            continue;
        }

        (void)catalog.resolve(reference);
        const auto& record = *std::ranges::lower_bound(source.records, reference, {},
                                                       &assets::asset_record::reference);
        selected.records.push_back(record);
        pending.insert(pending.end(), record.dependencies.begin(), record.dependencies.end());
        for (const auto& product : record.products)
        {
            pending.push_back(product.target);
        }
    }

    return assets::catalog::compile(std::move(selected));
}

/// @brief Pin one immutable view of all selected source bytes before any codec consumes them.
streaming::storage_mount capture(jobs::job_system& jobs, const assets::catalog& catalog,
                                 const streaming::storage_mount& loose)
{
    jobs::require_coordinator_thread();
    streaming::catalog_streamer storage{jobs, catalog, loose};
    streaming::storage_mount pinned;
    pinned.routes = loose.routes;
    std::size_t remaining = max_payload_bytes;
    for (const auto& route : loose.routes)
    {
        const auto extent = storage.describe(route.reference).byte_size;
        if (extent > remaining)
        {
            throw std::length_error("Source closure exceeds the logical byte budget");
        }

        remaining -= static_cast<std::size_t>(extent);
        auto bytes = std::make_shared<streaming::asset_bytes>();
        bytes->reserve(static_cast<std::size_t>(extent));
        constexpr streaming::streamer_limits limits;
        while (bytes->size() < extent)
        {
            const auto size =
                std::min(limits.max_read_bytes, static_cast<std::size_t>(extent) - bytes->size());
            streaming::read_result acquired;
            storage
                .read({route.reference, bytes->size(), size, route.revision},
                      [&acquired](streaming::read_stamp, streaming::read_result result) noexcept
                      {
                          acquired = std::move(result);
                      })
                .get();
            if (const auto* error = std::get_if<streaming::read_failure>(&acquired))
            {
                error->rethrow();
            }

            const auto& part = *std::get<std::shared_ptr<const streaming::asset_bytes>>(acquired);
            bytes->insert(bytes->end(), part.begin(), part.end());
        }

        pinned.sources.emplace(route.backing, streaming::memory_asset{std::move(bytes)});
    }

    for (const auto& [key, value] : loose.sources)
    {
        std::get<streaming::file_snapshot>(value).validate();
    }

    return pinned;
}

/// @brief Check the reference of an unprepared material against its declared typed links.
void require_material_link(const assets::asset_record& record,
                           std::optional<assets::asset_ref> link)
{
    if (link && !std::ranges::binary_search(record.dependencies, *link))
    {
        throw std::invalid_argument("Undeclared material dependency: " +
                                    assets::format_id(link->id));
    }
}

/// @brief Reuse the authored and prepared codecs for each supported representation.
asset_bundles::buffer prepare(const assets::asset_record& record,
                              const ui_content::construction& context,
                              std::span<const std::byte> source)
{
    using enum assets::asset_type;
    const auto ref = record.reference;
    if (assets::is_ui(ref.type))
    {
        return ui_content::encode_prepared(ui_content::prepare_view(ref, context));
    }

    if (ref.type == flow)
    {
        return ui_content::encode_prepared(ui_content::prepare_flow(ref, context));
    }

    if (ref.type == view_model)
    {
        return mvvm_content::encode_prepared(mvvm_content::parse_xml(as_text(source)));
    }

    const ui_content::xml_source xml{as_text(source), record.source.path};
    if (ref.type == palette)
    {
        return ui_content::encode_palette(*ui_content::parse_palette_xml(xml));
    }

    if (ref.type == material)
    {
        const auto value = ui_content::parse_material_xml(xml);
        if (const auto* base = std::get_if<ui_content::material_template>(&value))
        {
            require_material_link(record, base->shader);
            require_material_link(record, base->texture);
        }
        else
        {
            const auto& instance = std::get<ui_content::material_instance>(value);
            require_material_link(record, instance.source);
            require_material_link(record, instance.texture);
        }
    }

    return {source.begin(), source.end()};
}

/// @brief Append an editor-owned capture to the isolated catalog and memory mount.
assets::asset_ref add_generated(assets::catalog_document& draft, streaming::storage_mount& pinned,
                                assets::asset_type type, std::string_view xml,
                                const std::vector<assets::asset_ref>& dependencies = {})
{
    const assets::asset_ref ref{assets::allocate_id(draft), type};
    const auto key = assets::format_id(ref.id);
    draft.records.push_back({.reference = ref,
                             .source = {"generated", payload_name(ref.id)},
                             .byte_size = xml.size(),
                             .dependencies = dependencies});
    pinned.sources.emplace(key, streaming::memory_asset{std::make_shared<streaming::asset_bytes>(
                                    xml.begin(), xml.end())});
    pinned.routes.push_back({ref, draft.records.back().revision, key});
    return ref;
}

/// @brief Prepare a record or skip its compiler after verifying the prior result.
asset_bundles::buffer cook_record(const assets::asset_record& record,
                                  const ui_content::construction& context,
                                  const streaming::storage_mount& captured,
                                  std::optional<incremental_cook>& incremental,
                                  std::size_t remaining)
{
    if (incremental)
    {
        if (auto reused = incremental->reuse(record.reference, remaining))
        {
            return std::move(*reused);
        }
    }

    const auto key = assets::format_id(record.reference.id);
    const auto& memory = std::get<streaming::memory_asset>(captured.sources.at(key));
    auto encoded = prepare(record, context, std::as_bytes(std::span{*memory.bytes}));
    if (encoded.size() > remaining)
    {
        throw std::length_error("Cooked closure exceeds the logical byte budget");
    }

    if (incremental)
    {
        incremental->remember(record.reference, encoded);
    }

    return encoded;
}

/// @brief Validate the entire generation and publish the optional reuse index with its payloads.
void publish_cooked(const arguments& args, const assets::catalog& selected,
                    std::span<const assets::asset_ref> roots,
                    const streaming::storage_mount& captured, jobs::job_system& jobs)
{
    streaming::catalog_streamer storage{jobs, selected, captured};
    std::optional<incremental_cook> incremental;
    if (args.incremental || !args.previous.empty())
    {
        incremental.emplace(selected, captured, args.previous);
    }

    auto draft = selected.document();
    std::vector<asset_bundles::buffer> bytes;
    std::vector<asset_bundles::payload> inputs;
    std::vector<generation_file> files;
    bytes.reserve(draft.records.size());
    inputs.reserve(draft.records.size());
    files.reserve(draft.records.size() + 2);
    std::size_t remaining = max_payload_bytes;
    for (auto& record : draft.records)
    {
        const auto ref = record.reference;
        const auto& encoded =
            bytes.emplace_back(cook_record(record, {storage}, captured, incremental, remaining));
        remaining -= encoded.size();
        record.source = {"cooked", payload_name(ref.id)};
        inputs.push_back({ref, record.revision, encoded, {}, cooked_form(ref.type)});
        files.push_back({record.source.path, encoded});
    }

    const auto catalog = assets::catalog::compile(std::move(draft));
    asset_bundles::validate_inputs(catalog, roots, inputs);
    const auto xml = assets::write_xml(catalog);
    files.push_back({cooked_catalog_name, std::as_bytes(std::span{xml})});
    if (incremental)
    {
        files.push_back({cook_index_name, std::as_bytes(std::span{incremental->index_text()})});
    }

    publish(args.output, files);
    if (incremental)
    {
        std::cout << "Reused " << incremental->hits() << " of " << inputs.size()
                  << " cooked assets\n";
    }
}

/// @brief Translate one coherent project selection into a portable cooked generation.
cooked_project cook_generation(const arguments& args, const project_sources& sources)
{
    const auto project = application::load_project_descriptor(args.input);
    const streaming::file_snapshot catalog_file{project.catalog()};
    jobs::job_system jobs{2};
    auto roots = args.roots;
    if (!sources.flow.empty())
    {
        const auto graph = ui_content::parse_flow_xml({sources.flow, "Project Flow"});
        for (const auto& screen : graph.screens)
        {
            roots.push_back(screen.asset);
        }

        std::ranges::sort(roots);
        roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    }

    auto selected = select(application::read_project_catalog(project, jobs, {}), roots);
    const auto loose = application::prepare_project_mount(project, selected, {});
    auto pinned = capture(jobs, selected, loose);
    catalog_file.validate();
    cooked_project generated{};
    if (!sources.flow.empty() || !sources.palette.empty())
    {
        auto draft = selected.document();
        if (!sources.flow.empty())
        {
            const auto flow =
                add_generated(draft, pinned, assets::asset_type::flow, sources.flow, roots);
            generated.flow = flow.id;
            roots = {flow};
        }

        if (!sources.palette.empty())
        {
            const auto palette =
                add_generated(draft, pinned, assets::asset_type::palette, sources.palette);
            generated.palette = palette.id;
            roots.push_back(palette);
        }

        selected = assets::catalog::compile(std::move(draft));
    }

    publish_cooked(args, selected, roots, pinned, jobs);
    return generated;
}
} // namespace

/// @brief Cook the saved catalog roots selected by the content tool.
void cook(const arguments& args)
{
    (void)cook_generation(args, {});
}

/// @brief Include the editor's captured startup graph and palette in the cooked closure.
cooked_project cook_project(const arguments& args, const project_sources& sources)
{
    if (!sources.flow.empty() && !args.roots.empty())
    {
        throw std::invalid_argument("Select one packaged Flow");
    }

    return cook_generation(args, sources);
}
} // namespace atlas::content_tools
