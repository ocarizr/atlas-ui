/** @file @brief Assemble a relocatable runtime bundle from one cooked generation. */
#include "../content/commands.hpp"
#include "../content/generation.hpp"
#include <atlas/application/bundle_settings.hpp>
#include <atlas/streaming/asset_streamer.hpp>
#include <stdexcept>

namespace atlas::content_tools
{
namespace
{
/// @brief Resolve policy only for an explicitly selected matching source project.
asset_bundles::encryption encryption_for(const arguments& args, assets::namespace_id space)
{
    if (args.encryption_project.empty())
    {
        return {};
    }

    const auto project = application::load_project_descriptor(args.encryption_project);
    const auto project_xml =
        read_file(project.root(), project.catalog().filename().string(), max_catalog_bytes);
    const auto catalog = assets::read_xml({as_text(project_xml), "project catalog"});
    if (catalog.document().space != space)
    {
        throw std::invalid_argument("Encryption project does not own the cooked asset namespace");
    }

    const auto settings = application::load_bundle_settings(project);
    if (settings.algorithm == asset_crypto::suite::none)
    {
        throw std::invalid_argument("Bundle encryption is disabled in the project settings");
    }

    return {settings.algorithm, settings.default_key, settings.type_keys,
            application::project_bundle_keys(space)};
}
} // namespace

/// @brief Revalidate cooked identities and payloads before publishing any package output.
void package(const arguments& args)
{
    const auto directory = std::filesystem::canonical(args.input);
    const auto catalog_path =
        application::authorize_project_path(directory, directory / cooked_catalog_name);
    const streaming::file_snapshot catalog_file{catalog_path};
    const auto xml = read_file(directory, cooked_catalog_name, max_catalog_bytes);
    const auto catalog = assets::read_xml({as_text(xml), cooked_catalog_name});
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
        if (record.source.root != "cooked" || record.source.path != name)
        {
            throw std::invalid_argument("Invalid cooked locator for " + assets::format_id(ref.id));
        }

        snapshots.emplace_back(application::authorize_project_path(directory, directory / name));
    }

    std::size_t remaining = max_payload_bytes;
    for (const auto& record : records)
    {
        const auto ref = record.reference;
        const auto& payload =
            bytes.emplace_back(read_file(directory, record.source.path, remaining));
        remaining -= payload.size();
        roots.push_back(ref);
        inputs.push_back({ref, record.revision, payload, {}, cooked_form(ref.type)});
    }

    for (const auto& snapshot : snapshots)
    {
        snapshot.validate();
    }

    catalog_file.validate();
    const auto codec =
        args.compress ? asset_bundles::compression::zstd : asset_bundles::compression::none;
    const auto bundle = asset_bundles::write(
        catalog, roots, inputs,
        {.codec = codec, .protection = encryption_for(args, catalog.document().space)});
    std::vector<generation_file> files;
    files.reserve(bundle.members.size() + 1);
    files.push_back({manifest_name, bundle.manifest});
    for (const auto& member : bundle.members)
    {
        files.push_back({member.name, member.bytes});
    }

    publish(args.output, files);
}
} // namespace atlas::content_tools
