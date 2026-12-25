/** @file @brief Compare real loose and relocated CLI package mounts without a window. */
#include "project_assets.hpp"
#include <atlas/application/bundle_settings.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <iostream>

/// @brief Load and construct the same viewport UI from the relocated package and loose project.
int main(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
    {
        return 2;
    }

    using namespace atlas;
    jobs::job_system jobs{2};
    const auto project = application::load_project_descriptor(argv[1]);
    if (!project)
    {
        return 1;
    }

    const auto catalog = application::read_project_catalog(*project, jobs, {});
    if (!catalog)
    {
        return 1;
    }

    auto mount = application::prepare_project_mount(*project, *catalog, {});
    if (!mount)
    {
        return 1;
    }

    streaming::catalog_streamer loose{jobs, *catalog, std::move(*mount)};
    std::error_code error;
    const auto path = std::filesystem::canonical(argv[2], error);
    if (error)
    {
        return 1;
    }

    streaming::bundle_mount package{path, "manifest.atlas"};
    const bool encrypted = argc == 5 && std::string_view{argv[4]} == "--encrypted";
    if (encrypted)
    {
        package.expected_space = catalog->document().space;
        package.require_encryption = true;
        package.keys = application::project_bundle_keys(*package.expected_space);
    }

    streaming::catalog_streamer bundled{jobs, package};
    const auto view_id = assets::try_parse_id(argv[3]);
    if (!loose.valid() || !bundled.valid() || !view_id.has_value())
    {
        return 1;
    }

    const assets::asset_ref view{*view_id.value_if(), assets::asset_type::ui};
    const auto prepared = ui_content::prepare_view(view, {loose});
    const auto loaded = ui_content::load_prepared(view, {bundled});
    if (!prepared || !loaded)
    {
        return 1;
    }

    const auto view_bytes = ui_content::try_encode_prepared(*prepared);
    if (!bundled.is_prepared(view) || !view_bytes ||
        view_bytes != ui_content::try_encode_prepared(*loaded))
    {
        std::cerr << "Prepared viewport content differs from its loose source\n";
        return 1;
    }

    const auto instance = ui_content::build_prepared(*loaded, {bundled});
    if (argc == 5 && !encrypted)
    {
        const auto flow_id = assets::try_parse_id(argv[4]);
        if (!flow_id.has_value())
        {
            return 1;
        }

        const assets::asset_ref flow{*flow_id.value_if(), assets::asset_type::flow};
        const auto expected = ui_content::prepare_flow(flow, {loose});
        const auto actual = ui_content::load_prepared_flow(flow, {bundled});
        if (!expected || !actual)
        {
            return 1;
        }

        const auto flow_bytes = ui_content::try_encode_prepared(*expected);
        if (!flow_bytes || flow_bytes != ui_content::try_encode_prepared(*actual) ||
            !ui_content::build_prepared_flow(*actual, {bundled}))
        {
            std::cerr << "Prepared Flow differs from its loose source\n";
            return 1;
        }
    }

    return instance ? 0 : 1;
}
