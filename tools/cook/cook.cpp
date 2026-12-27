/** @file @brief Capture the selected authored snapshot and prepare typed viewport content. */
#include "../content/generation.hpp"
#include "content_build.hpp"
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
std::optional<assets::catalog> select(const assets::catalog& catalog,
                                      std::span<const assets::asset_ref> roots)
{
    const std::set unique(roots.begin(), roots.end());
    if (unique.size() != roots.size())
    {
        return std::nullopt;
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

        if (!catalog.try_resolve(reference).has_value())
        {
            return std::nullopt;
        }

        const auto& record = *std::ranges::lower_bound(source.records, reference, {},
                                                       &assets::asset_record::reference);
        selected.records.push_back(record);
        pending.insert(pending.end(), record.dependencies.begin(), record.dependencies.end());
        for (const auto& product : record.products)
        {
            pending.push_back(product.target);
        }
    }

    auto compiled = assets::try_compile(std::move(selected));
    if (!compiled.has_value())
    {
        return std::nullopt;
    }

    return std::move(*compiled.value_if());
}

/// @brief Pin one immutable view of all selected source bytes before any codec consumes them.
std::optional<streaming::storage_mount> capture(jobs::job_system& jobs,
                                                const assets::catalog& catalog,
                                                const streaming::storage_mount& loose)
{
    if (!jobs::is_coordinator_thread())
    {
        return std::nullopt;
    }

    streaming::catalog_streamer storage{jobs, catalog, loose};
    if (!storage.valid())
    {
        return std::nullopt;
    }

    streaming::storage_mount pinned;
    pinned.routes = loose.routes;
    std::size_t remaining = max_payload_bytes;
    for (const auto& route : loose.routes)
    {
        const auto metadata = storage.try_metadata(route.reference);
        if (!metadata.has_value())
        {
            return std::nullopt;
        }

        const auto extent = metadata.value_if()->byte_size;
        if (extent > remaining)
        {
            return std::nullopt;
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
            auto admission = storage.try_read(
                {route.reference, bytes->size(), size, route.revision},
                [&acquired](streaming::read_stamp, streaming::read_result result) noexcept
                {
                    acquired = std::move(result);
                });
            if (!admission.has_value() || !admission.value_if()->get().delivered())
            {
                return std::nullopt;
            }

            const auto* part =
                std::get_if<std::shared_ptr<const streaming::asset_bytes>>(&acquired);
            if (!part || !*part || (*part)->size() != size)
            {
                return std::nullopt;
            }

            bytes->insert(bytes->end(), (*part)->begin(), (*part)->end());
        }

        pinned.sources.emplace(route.backing, streaming::memory_asset{std::move(bytes)});
    }

    for (const auto& [key, value] : loose.sources)
    {
        const auto* file = std::get_if<streaming::file_snapshot>(&value);
        if (!file || !file->valid() || !file->validate())
        {
            return std::nullopt;
        }
    }

    return pinned;
}

/// @brief Check the reference of an unprepared material against its declared typed links.
bool known_material_link(const assets::asset_record& record, std::optional<assets::asset_ref> link)
{
    return !link || std::ranges::binary_search(record.dependencies, *link);
}

/// @brief Reuse the authored and prepared codecs for each supported representation.
std::optional<asset_bundles::buffer> prepare(const assets::asset_record& record,
                                             const ui_content::construction& context,
                                             std::span<const std::byte> source)
{
    using enum assets::asset_type;
    const auto ref = record.reference;
    if (assets::is_ui(ref.type))
    {
        const auto prepared = ui_content::prepare_view(ref, context);
        return prepared ? ui_content::try_encode_prepared(*prepared) : std::nullopt;
    }

    if (ref.type == flow)
    {
        const auto prepared = ui_content::prepare_flow(ref, context);
        return prepared ? ui_content::try_encode_prepared(*prepared) : std::nullopt;
    }

    if (ref.type == view_model)
    {
        const auto parsed = mvvm_content::try_parse_xml(as_text(source));
        if (!parsed.has_value())
        {
            return std::nullopt;
        }

        auto encoded = mvvm_content::try_encode_prepared(*parsed.value_if());
        if (!encoded.has_value())
        {
            return std::nullopt;
        }

        return std::move(*encoded.value_if());
    }

    const ui_content::xml_source xml{as_text(source), record.source.path};
    if (ref.type == palette)
    {
        const auto parsed = ui_content::parse_palette_xml(xml);
        return parsed ? ui_content::try_encode_palette(*parsed) : std::nullopt;
    }

    if (ref.type == material)
    {
        const auto value = ui_content::parse_material_xml(xml);
        if (!value)
        {
            return std::nullopt;
        }

        if (const auto* base = std::get_if<ui_content::material_template>(&*value))
        {
            if (!known_material_link(record, base->shader) ||
                !known_material_link(record, base->texture))
            {
                return std::nullopt;
            }
        }
        else
        {
            const auto* instance = std::get_if<ui_content::material_instance>(&*value);
            if (!instance || !known_material_link(record, instance->source) ||
                !known_material_link(record, instance->texture))
            {
                return std::nullopt;
            }
        }
    }

    return asset_bundles::buffer{source.begin(), source.end()};
}

/// @brief Append an editor-owned capture to the isolated catalog and memory mount.
std::optional<assets::asset_ref>
add_generated(assets::catalog_document& draft, streaming::storage_mount& pinned,
              assets::asset_type type, std::string_view xml,
              const std::vector<assets::asset_ref>& dependencies = {})
{
    const auto allocated = assets::try_allocate_id(draft);
    if (!allocated.has_value())
    {
        return std::nullopt;
    }

    const assets::asset_ref ref{*allocated.value_if(), type};
    const auto formatted = assets::try_format_id(ref.id);
    if (!formatted.has_value())
    {
        return std::nullopt;
    }

    const auto& key = *formatted.value_if();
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
std::optional<asset_bundles::buffer> cook_record(const assets::asset_record& record,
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

    const auto key = assets::try_format_id(record.reference.id);
    if (!key.has_value())
    {
        return std::nullopt;
    }

    const auto source = captured.sources.find(*key.value_if());
    if (source == captured.sources.end())
    {
        return std::nullopt;
    }

    const auto* memory = std::get_if<streaming::memory_asset>(&source->second);
    if (!memory || !memory->bytes)
    {
        return std::nullopt;
    }

    auto encoded = prepare(record, context, std::as_bytes(std::span{*memory->bytes}));
    if (!encoded || encoded->size() > remaining)
    {
        return std::nullopt;
    }

    if (incremental && !incremental->remember(record.reference, *encoded))
    {
        return std::nullopt;
    }

    return encoded;
}

/// @brief Validate the entire generation and publish the optional reuse index with its payloads.
bool publish_cooked(const arguments& args, const assets::catalog& selected,
                    std::span<const assets::asset_ref> roots,
                    const streaming::storage_mount& captured, jobs::job_system& jobs)
{
    streaming::catalog_streamer storage{jobs, selected, captured};
    if (!storage.valid())
    {
        return false;
    }

    std::optional<incremental_cook> incremental;
    if (args.incremental || !args.previous.empty())
    {
        if (!incremental.emplace(selected, captured, args.previous).valid())
        {
            return false;
        }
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
        auto candidate = cook_record(record, {storage}, captured, incremental, remaining);
        if (!candidate)
        {
            std::cerr << "Could not prepare " << record.source.path << '\n';
            return false;
        }

        const auto& encoded = bytes.emplace_back(std::move(*candidate));
        remaining -= encoded.size();
        record.source = {"cooked", payload_name(ref.id)};
        inputs.push_back({ref, record.revision, encoded, {}, cooked_form(ref.type)});
        files.push_back({record.source.path, encoded});
    }

    const auto compiled = assets::try_compile(std::move(draft));
    if (!compiled.has_value())
    {
        return false;
    }

    const auto& catalog = *compiled.value_if();
    const auto validated = asset_bundles::validate_inputs(catalog, roots, inputs);
    if (const auto* error = validated.error_if())
    {
        std::cerr << error->message << '\n';
        return false;
    }

    const auto written = assets::try_write_xml(catalog);
    if (!written.has_value())
    {
        return false;
    }

    const auto& xml = *written.value_if();
    files.push_back({cooked_catalog_name, std::as_bytes(std::span{xml})});
    if (incremental)
    {
        files.push_back({cook_index_name, std::as_bytes(std::span{incremental->index_text()})});
    }

    if (!publish(args.output, files))
    {
        return false;
    }

    if (incremental)
    {
        std::cout << "Reused " << incremental->hits() << " of " << inputs.size()
                  << " cooked assets\n";
    }

    return true;
}

/// @brief Append editor-owned captures only after all source bytes were admitted.
std::optional<cooked_project> include_captures(const project_sources& sources,
                                               assets::catalog& selected,
                                               streaming::storage_mount& pinned,
                                               std::vector<assets::asset_ref>& roots)
{
    cooked_project generated{};
    if (!sources.flow.empty() || !sources.palette.empty())
    {
        auto draft = selected.document();
        if (!sources.flow.empty())
        {
            const auto flow =
                add_generated(draft, pinned, assets::asset_type::flow, sources.flow, roots);
            if (!flow)
            {
                return std::nullopt;
            }

            generated.flow = flow->id;
            roots = {*flow};
        }

        if (!sources.palette.empty())
        {
            const auto palette =
                add_generated(draft, pinned, assets::asset_type::palette, sources.palette);
            if (!palette)
            {
                return std::nullopt;
            }

            generated.palette = palette->id;
            roots.push_back(*palette);
        }

        auto compiled = assets::try_compile(std::move(draft));
        if (!compiled.has_value())
        {
            return std::nullopt;
        }

        selected = std::move(*compiled.value_if());
    }

    return generated;
}

/// @brief Translate one coherent project selection into a portable cooked generation.
std::optional<cooked_project> cook_generation(const arguments& args, const project_sources& sources)
{
    const auto project = application::load_project_descriptor(args.input);
    if (!project)
    {
        return std::nullopt;
    }

    const auto path = project->catalog();
    if (!path)
    {
        return std::nullopt;
    }

    const streaming::file_snapshot catalog_file{*path};
    if (!catalog_file.valid())
    {
        return std::nullopt;
    }

    jobs::job_system jobs{2};
    auto roots = args.roots;
    if (!sources.flow.empty())
    {
        const auto graph = ui_content::parse_flow_xml({sources.flow, "Project Flow"});
        if (!graph)
        {
            return std::nullopt;
        }

        for (const auto& screen : graph->screens)
        {
            roots.push_back(screen.asset);
        }

        std::ranges::sort(roots);
        roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    }

    const auto catalog = application::read_project_catalog(*project, jobs, {});
    if (!catalog)
    {
        return std::nullopt;
    }

    auto selected = select(*catalog, roots);
    if (!selected)
    {
        return std::nullopt;
    }

    const auto loose = application::prepare_project_mount(*project, *selected, {});
    if (!loose)
    {
        return std::nullopt;
    }

    auto acquired = capture(jobs, *selected, *loose);
    if (!acquired)
    {
        return std::nullopt;
    }

    auto& pinned = *acquired;
    if (!catalog_file.validate())
    {
        return std::nullopt;
    }

    const auto generated = include_captures(sources, *selected, pinned, roots);
    if (!generated)
    {
        return std::nullopt;
    }

    if (!publish_cooked(args, *selected, roots, pinned, jobs))
    {
        return std::nullopt;
    }

    return generated;
}
} // namespace

/// @brief Include the editor's captured startup graph and palette in the cooked closure.
std::optional<cooked_project> cook_project(const arguments& args, const project_sources& sources)
{
    if (!sources.flow.empty() && !args.roots.empty())
    {
        return std::nullopt;
    }

    return cook_generation(args, sources);
}
} // namespace atlas::content_tools
