/** @file @brief Compare real loose and relocated CLI package mounts without a window. */
#include "project_assets.hpp"
#include <atlas/ui_content/prepared.hpp>
#include <cstdio>
#include <iostream>

/// @brief Load and construct the same viewport UI from the relocated package and loose project.
int main(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
    {
        return 2;
    }

    try
    {
        using namespace atlas;
        jobs::job_system jobs{2};
        const auto project = application::load_project_descriptor(argv[1]);
        const auto catalog = application::read_project_catalog(project, jobs, {});
        streaming::catalog_streamer loose{jobs, catalog,
                                          application::prepare_project_mount(project, catalog, {})};
        const streaming::bundle_mount package{std::filesystem::canonical(argv[2]),
                                              "manifest.atlas"};
        streaming::catalog_streamer bundled{jobs, package};
        const assets::asset_ref view{assets::parse_id(argv[3]), assets::asset_type::ui};
        const auto prepared = ui_content::prepare_view(view, {loose});
        const auto loaded = ui_content::load_prepared(view, {bundled});
        if (!bundled.is_prepared(view) ||
            ui_content::encode_prepared(prepared) != ui_content::encode_prepared(loaded))
        {
            std::cerr << "Prepared viewport content differs from its loose source\n";
            return 1;
        }

        const auto instance = ui_content::build_prepared(loaded, {bundled});
        if (argc == 5)
        {
            const assets::asset_ref flow{assets::parse_id(argv[4]), assets::asset_type::flow};
            const auto expected = ui_content::prepare_flow(flow, {loose});
            const auto actual = ui_content::load_prepared_flow(flow, {bundled});
            if (ui_content::encode_prepared(expected) != ui_content::encode_prepared(actual) ||
                !ui_content::build_prepared_flow(actual, {bundled}))
            {
                std::cerr << "Prepared Flow differs from its loose source\n";
                return 1;
            }
        }

        return instance ? 0 : 1;
    }
    catch (const std::exception& error)
    {
        std::fputs(error.what(), stderr);
        std::fputc('\n', stderr);
        return 1;
    }
    catch (...)
    {
        std::fputs("Unknown error during package verification\n", stderr);
        return 1;
    }
}
