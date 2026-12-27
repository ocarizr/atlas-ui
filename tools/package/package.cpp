/** @file @brief Assemble a relocatable runtime bundle from one cooked generation. */
#include "../content/generation.hpp"
#include "content_build.hpp"
#include <atlas/application/bundle_settings.hpp>
#include <atlas/streaming/asset_streamer.hpp>

#include <iostream>

namespace atlas::content_tools
{
namespace
{
/// @brief Resolve policy only for an explicitly selected matching source project.
bool encryption_for(const arguments& args, assets::namespace_id space,
                    asset_bundles::encryption& output)
{
    if (args.encryption_project.empty())
    {
        return true;
    }

    const auto project = application::load_project_descriptor(args.encryption_project);
    if (!project)
    {
        return false;
    }

    const auto catalog_path = project->catalog();
    if (!catalog_path)
    {
        return false;
    }

    const auto project_xml =
        read_file(project->root(), catalog_path->filename(), max_catalog_bytes);
    if (!project_xml)
    {
        return false;
    }

    const auto catalog = assets::try_read_xml({as_text(*project_xml), "project catalog"});
    if (!catalog.has_value() || catalog.value_if()->document().space != space)
    {
        return false;
    }

    const auto settings = application::load_bundle_settings(*project);
    if (!settings || settings->algorithm == asset_crypto::suite::none)
    {
        return false;
    }

    output.algorithm = settings->algorithm;
    output.default_key = settings->default_key;
    output.type_keys = settings->type_keys;
    output.keys = application::project_bundle_keys(space);
    return true;
}

/// @brief Keep package output private until encryption policy and validation succeed.
bool publish_package(const arguments& args, const assets::catalog& catalog,
                     std::span<const assets::asset_ref> roots,
                     std::span<const asset_bundles::payload> inputs)
{
    asset_bundles::options options;
    options.codec =
        args.compress ? asset_bundles::compression::zstd : asset_bundles::compression::none;
    if (!encryption_for(args, catalog.document().space, options.protection))
    {
        return false;
    }

    const auto built = asset_bundles::write(catalog, roots, inputs, options);
    if (const auto* error = built.error_if())
    {
        std::cerr << error->message << '\n';
        return false;
    }

    const auto& bundle = *built.value_if();
    std::vector<generation_file> files;
    files.reserve(bundle.members.size() + 1);
    files.push_back({manifest_name, bundle.manifest});
    for (const auto& member : bundle.members)
    {
        files.push_back({member.name, member.bytes});
    }

    return publish(args.output, files);
}
} // namespace

/// @brief Revalidate cooked identities and payloads before publishing any package output.
bool package(const arguments& args)
{
    std::error_code error;
    const auto directory = std::filesystem::canonical(args.input, error);
    if (error)
    {
        return false;
    }

    const auto catalog_path =
        application::authorize_project_path(directory, directory / cooked_catalog_name);
    if (!catalog_path)
    {
        return false;
    }

    const streaming::file_snapshot catalog_file{*catalog_path};
    if (!catalog_file.valid())
    {
        return false;
    }

    const auto xml = read_file(directory, cooked_catalog_name, max_catalog_bytes);
    if (!xml)
    {
        return false;
    }

    const auto parsed = assets::try_read_xml({as_text(*xml), cooked_catalog_name});
    if (!parsed.has_value())
    {
        return false;
    }

    const auto& catalog = *parsed.value_if();
    const auto& records = catalog.document().records;
    std::vector<assets::asset_ref> roots;
    std::vector<asset_bundles::buffer> bytes;
    std::vector<asset_bundles::payload> inputs;
    std::vector<streaming::file_snapshot> snapshots;
    roots.reserve(records.size());
    bytes.reserve(records.size());
    inputs.reserve(records.size());
    snapshots.reserve(records.size());
    for (const auto& record : records)
    {
        const auto ref = record.reference;
        const auto name = payload_name(ref.id);
        if (name.empty() || record.source.root != "cooked" || record.source.path != name)
        {
            return false;
        }

        const auto path = application::authorize_project_path(directory, directory / name);
        if (!path || !snapshots.emplace_back(*path).valid())
        {
            return false;
        }
    }

    std::size_t remaining = max_payload_bytes;
    for (const auto& record : records)
    {
        const auto ref = record.reference;
        auto read = read_file(directory, record.source.path, remaining);
        if (!read)
        {
            return false;
        }

        const auto& payload = bytes.emplace_back(std::move(*read));
        remaining -= payload.size();
        roots.push_back(ref);
        inputs.push_back({ref, record.revision, payload, {}, cooked_form(ref.type)});
    }

    for (const auto& snapshot : snapshots)
    {
        if (!snapshot.validate())
        {
            return false;
        }
    }

    if (!catalog_file.validate())
    {
        return false;
    }

    return publish_package(args, catalog, roots, inputs);
}
} // namespace atlas::content_tools
