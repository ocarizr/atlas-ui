/** @file @brief Independent catalog-backed generation sources shared by runtime parity scenarios.
 */
#pragma once
#include <atlas/ui_content/prepared.hpp>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>

namespace atlas::ui_content::tests
{
/// @brief Every scenario owns its catalog mount and joins streamer work before pool destruction.
class generation_content_fixture : public testing::Test
{
  protected:
    void SetUp() override
    {
        assets::catalog_document source;
        source.space = assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23");
        model_asset = add(source, assets::asset_type::view_model, "generation_model.xml");
        widget_asset = add(source, assets::asset_type::widget, "generation_widget.xml");
        menu_asset = add(source, assets::asset_type::menu, "generation_host.xml");
        script_asset = add(source, assets::asset_type::script, "entry.lua",
                           "local counter = model.field('counter'); return {tick=function() "
                           "model.add_integer(counter,1) end}");
        texture_asset = add(source, assets::asset_type::texture, "entry.bin", "image");
        standalone_widget =
            add(source, assets::asset_type::widget, "standalone_widget.xml",
                R"(<ui version="2" kind="widget"><element id="badge" panel="overlay" width="37"/>
                 <element id="icon" parent="badge" panel="leaf" width="12" height="12"/>
               </ui>)");
        const auto asset = assets::format_id(standalone_widget.id);
        standalone_view = add(
            source, assets::asset_type::ui, "standalone_view.xml",
            R"(<ui version="5" kind="ui"><element id="root" panel="vertical"/>
                 <element id="first" parent="root" panel="overlay"><widget asset=")" +
                asset +
                R"("/></element><element id="second" parent="root" panel="overlay"><widget asset=")" +
                asset + R"("/></element></ui>)");
        storage = std::make_unique<streaming::catalog_streamer>(
            jobs, assets::catalog::compile(std::move(source)), std::move(backing));
    } ///< IDs intentionally match the ordinary authored XML fixture references.

    static std::string read(const char* name)
    {
        std::ifstream input{std::string{ATLAS_GENERATION_DATA} + "/" + name, std::ios::binary};
        if (!input)
        {
            ADD_FAILURE() << "Missing generation fixture " << name;
            return {};
        }

        return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    } ///< Read XML test data only; production acquisition uses the memory streamer below.

    assets::asset_ref add(assets::catalog_document& source, assets::asset_type type,
                          const char* name, const std::string& text = {})
    {
        const auto bytes = text.empty() ? read(name) : text;
        const assets::asset_ref ref{assets::allocate_id(source), type};
        source.records.push_back({ref, {"generation", name}, 1, bytes.size()});
        backing.sources.emplace(
            name, streaming::memory_asset{
                      std::make_shared<const streaming::asset_bytes>(bytes.begin(), bytes.end())});
        backing.routes.push_back({ref, 1, name, 0});
        return ref;
    } ///< Publish one private source range with an exact revision.

    jobs::job_system jobs{2};         ///< Outlives the streamer and all generated views.
    streaming::storage_mount backing; ///< Transferred into this scenario's typed mount.
    std::unique_ptr<streaming::catalog_streamer> storage; ///< Isolated owner storage boundary.
    assets::asset_ref model_asset{};                      ///< Typed source ViewModel.
    assets::asset_ref widget_asset{};                     ///< Reusable entry template.
    assets::asset_ref menu_asset{};                       ///< Generated host screen.
    assets::asset_ref script_asset{};  ///< Optional entry-local script in the same private mount.
    assets::asset_ref texture_asset{}; ///< Typed identity used for delayed completion admission.
    assets::asset_ref standalone_widget{}; ///< Reusable source with no collection contract.
    assets::asset_ref standalone_view{};   ///< Consumer with two independent placements.
};
} // namespace atlas::ui_content::tests
