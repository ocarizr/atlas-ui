/** @file @brief Invalid cross-document references preserve the previous live composition. */
#include "composition_fixture.hpp"
#include "xml_support.hpp"
#include <array>

namespace atlas::ui_content::tests
{
/// @brief Malformed field/model/script routes cannot publish a partially constructed UI.
TEST_F(composition_fixture, RejectsMissingAndWrongTypeSourcesAndModelFields)
{
    const auto source = loaded_document(ui_asset, {*storage});
    auto active = instance::build(source, {*storage});
    auto invalid = source;
    invalid.models.front().source.id = script_asset.id;
    EXPECT_FALSE(instance::build(invalid, {*storage}));

    invalid = source;
    auto missing = script_asset;
    missing.id.local = 99;
    invalid.elements[1].script = behavior{missing, "hud"};
    EXPECT_FALSE(instance::build(invalid, {*storage}));

    invalid = source;
    invalid.elements[1].properties.front().binding.source = "xp";
    EXPECT_FALSE(instance::build(invalid, {*storage}));

    invalid = source;
    invalid.elements[1].actions.front().binding.arguments.front() = true;
    EXPECT_FALSE(instance::build(invalid, {*storage}));

    EXPECT_EQ(active->scripts().inspect().instances, 2U);
    EXPECT_TRUE(active->tree().contains(active->find("button")));
}

/// @brief Reject incomplete host capabilities before publishing any script or input bindings.
TEST_F(composition_fixture, RejectsInvalidServiceBeforePublishingTheView)
{
    const auto source = loaded_document(ui_asset, {*storage});
    const std::array<scripting::service_definition, 1> services{};
    construction options{*storage};
    options.services = services;
    EXPECT_FALSE(instance::build(source, options));
    EXPECT_TRUE(instance::build(source, {*storage}));
}

/// @brief Failed XML model admission must not disturb a previously active owner.
TEST_F(composition_fixture, RejectsMalformedModelWithoutPublishingPartialBindings)
{
    auto source = loaded_document(ui_asset, {*storage});
    const auto active = instance::build(source, {*storage});
    ASSERT_NE(active, nullptr);
    assets::catalog_document draft;
    draft.space = vm_asset.id.space;
    source.models.front().source = add(draft, assets::asset_type::view_model, "bad.xml", "<bad/>");
    streaming::catalog_streamer malformed{jobs, assets::catalog::compile(std::move(draft)),
                                          std::move(backing)};
    EXPECT_EQ(instance::build(source, {malformed}), nullptr);
    EXPECT_EQ(active->scripts().inspect().instances, 2U);
    EXPECT_TRUE(active->tree().contains(active->find("button")));
}

/// @brief Native factories cannot silently take precedence over a newer authored revision.
TEST_F(composition_fixture, RejectsStaleFactoryAndCancelledBuild)
{
    const auto source = loaded_document(ui_asset, {*storage});
    const std::array stale{prepared_model{vm_asset, 2, generated::make_ui_content_fixture}};
    EXPECT_FALSE(instance::build(source, {*storage, stale}));

    std::stop_source stop;
    stop.request_stop();
    const construction cancelled{*storage, {}, {}, {}, {.cancellation = stop.get_token()}};
    EXPECT_FALSE(instance::build(source, cancelled));
    EXPECT_FALSE(ui_content::load(ui_asset, cancelled));
}
} // namespace atlas::ui_content::tests
