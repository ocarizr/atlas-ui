/** @file @brief Compare real loose and relocated CLI package mounts without a window. */
#include "project_assets.hpp"
#include <atlas/application/bundle_settings.hpp>
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <iostream>

namespace
{
using namespace atlas;

/// @brief Execute one owner frame from the package alone and publish only its committed change.
int tick_package(jobs::job_system& jobs, const std::filesystem::path& root, assets::asset_ref view)
{
    streaming::catalog_streamer storage{jobs, streaming::bundle_mount{root, "manifest.atlas"}};
    if (!storage.valid())
    {
        if (storage.try_metadata(view).has_value())
        {
            std::cerr << "Rejected mount published metadata\n";
            return 1;
        }

        std::cerr << storage.mount_error() << '\n';
        return 1;
    }

    const auto prepared = ui_content::load_prepared(view, {storage});
    const auto live = prepared ? ui_content::build_prepared(*prepared, {storage}) : nullptr;
    auto* model = live ? live->try_model("hud") : nullptr;
    if (!model)
    {
        std::cerr << "Missing packaged HUD\n";
        return 1;
    }

    const auto field = model->description().field("xp");
    const auto before = model->integer(field);
    ui::layout_engine layout{jobs.dispatcher()};
    auto& tree = live->tree();
    auto& input = live->input();
    const auto geometry = layout.update(tree, {0, 0, 160, 100});
    if (!before || layout.statistics().failed || !live->begin_models(2) ||
        !input.begin_frame(2, tree.snapshot(), geometry) || !input.process({}) || !input.tick() ||
        !live->synchronize() || !tree.apply(tree.commands().seal()) || !input.late_tick() ||
        !input.end_frame())
    {
        std::cerr << "Could not finish the packaged UI frame\n";
        return 1;
    }

    const auto after = model->integer(field);
    if (!after)
    {
        return 1;
    }

    std::cout << "xp " << *before << " -> " << *after << '\n';
    return 0;
}
} // namespace

/// @brief Load and construct the same viewport UI from the relocated package and loose project.
int main(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
    {
        return 2;
    }

    using namespace atlas;
    jobs::job_system jobs{2};
    const auto view_id = assets::try_parse_id(argv[3]);
    std::error_code error;
    const auto path = std::filesystem::canonical(argv[2], error);
    if (error || !view_id.has_value())
    {
        return 1;
    }

    const assets::asset_ref view{*view_id.value_if(), assets::asset_type::ui};
    if (argc == 4 && std::string_view{argv[1]} == "--tick")
    {
        return tick_package(jobs, path, view);
    }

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
    streaming::bundle_mount package{path, "manifest.atlas"};
    const bool encrypted = argc == 5 && std::string_view{argv[4]} == "--encrypted";
    if (encrypted)
    {
        package.expected_space = catalog->document().space;
        package.require_encryption = true;
        package.keys = application::project_bundle_keys(*package.expected_space);
    }

    streaming::catalog_streamer bundled{jobs, package};
    if (!loose.valid() || !bundled.valid())
    {
        return 1;
    }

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
