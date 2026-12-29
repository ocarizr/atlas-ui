/** @file @brief Project typography references and sparse inheritance. */
#include "composition_fixture.hpp"
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <atlas/ui_content/text_style.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Explicit defaults survive serialization and the dependency is mandatory.
TEST(text_style_preset, PreservesSparseOverrides)
{
    const auto view = parsed_document(
        {R"(<ui version="1"><element panel="leaf" id="title"><rich-text-box preset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002" value="ab" italic="false"><run start="0" length="1" weight="400"/><paragraph spacing="4"/></rich-text-box></element></ui>)"});
    ASSERT_EQ(view.elements.size(), 1U);
    const auto xml = write_xml(view);
    EXPECT_EQ(write_xml(parsed_document({xml})), xml);
    EXPECT_NE(xml.find("italic=\"false\""), xml.npos);
    EXPECT_EQ(xml.find("family="), xml.npos);
    const assets::asset_ref ref{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::ui};
    prepared_view prepared{ref, view, {{ref, 1}}, {}, {}};
    EXPECT_FALSE(try_encode_prepared(prepared));
    const assets::asset_ref style{{ref.id.space, 2}, assets::asset_type::text_style};
    prepared.dependencies.push_back({style, 2});
    const auto decoded = decoded_view(encoded_bytes(prepared));
    EXPECT_EQ(write_xml(decoded.view), xml);
    ASSERT_EQ(decoded.view.elements.size(), 1U);
    auto box = decoded.view.elements.front().text_box.value_or(text_box_definition{});
    if (!box.preset)
    {
        ADD_FAILURE() << "Missing box.preset";
        return;
    }

    EXPECT_EQ(box.preset->source, style);
    text_style_preset preset{
        "Title",
        {.size = 29, .weight = 650, .italic = true, .alignment = ui::paragraph_alignment::end}};
    auto initial = resolve_text_style(box, preset);
    if (!initial)
    {
        ADD_FAILURE() << "Missing initial";
        return;
    }

    if (!initial->rich)
    {
        ADD_FAILURE() << "Missing initial->rich";
        return;
    }

    ASSERT_EQ(initial->rich->runs.size(), 1U);
    EXPECT_EQ(initial->rich->runs.front().style.size, 29);
    auto updated = preset.style;
    updated.size = 34;
    updated.color[1] = 0.25F;
    ASSERT_TRUE(update_text_style(preset, updated));
    ASSERT_TRUE(detach_text_style(box, preset));
    EXPECT_FALSE(box.preset);
    EXPECT_FALSE(box.options.style.italic);
    EXPECT_EQ(box.options.style.weight, 650U);
    if (!box.options.rich)
    {
        ADD_FAILURE() << "Missing box.options.rich";
        return;
    }

    const auto& rich = *box.options.rich;
    ASSERT_EQ(rich.runs.size(), 1U);
    EXPECT_EQ(rich.runs.front().style.weight, 400U);
    EXPECT_FALSE(rich.runs.front().style.italic);
    EXPECT_EQ(rich.runs.front().style.size, 34);
    EXPECT_EQ(rich.runs.front().style.color[1], 0.25F);
    ASSERT_EQ(rich.paragraphs.size(), 1U);
    EXPECT_EQ(rich.paragraphs.front().alignment, ui::paragraph_alignment::end);
    EXPECT_EQ(rich.paragraphs.front().spacing, 4);
}

/// @brief A renamed asset updates consumers independently of their local defaults.
TEST(text_style_preset, UpdatesUntilDetached)
{
    auto preset =
        create_text_style("Heading & title", {.family = "Arial", .size = 36, .underline = true});
    if (!preset)
    {
        ADD_FAILURE() << "Missing preset";
        return;
    }

    auto restored = parse_text_style_xml(write_text_style_xml(*preset));
    if (!restored)
    {
        ADD_FAILURE() << "Missing restored";
        return;
    }

    EXPECT_EQ(restored->style, preset->style);
    EXPECT_EQ(restored->name, preset->name);
    const assets::asset_ref ref{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::text_style};
    text_box_definition first;
    text_box_definition second;
    ASSERT_TRUE(apply_text_style(first, ref));
    ASSERT_TRUE(apply_text_style(second, ref, text_style_binding::underline));
    auto original = resolve_text_style(first, *preset);
    if (!original)
    {
        ADD_FAILURE() << "Missing original";
        return;
    }

    EXPECT_TRUE(original->style.underline);
    preset->name = "Hero";
    ASSERT_TRUE(update_text_style(*preset, {.size = 48, .underline = true}));
    auto changed = resolve_text_style(first, *preset);
    if (!changed)
    {
        ADD_FAILURE() << "Missing changed";
        return;
    }

    EXPECT_EQ(changed->style.size, 48);
    ASSERT_TRUE(detach_text_style(second, *preset));
    EXPECT_FALSE(second.options.style.underline);
    EXPECT_EQ(second.options.style.size, 48);
    ASSERT_TRUE(update_text_style(*preset, {.size = 64}));
    EXPECT_EQ(second.options.style.size, 48);
    EXPECT_FALSE(update_text_style(*preset, {.size = 0}));
    EXPECT_EQ(preset->style.size, 64);
    EXPECT_FALSE(apply_text_style(first, {}, 0));
    if (!first.preset)
    {
        ADD_FAILURE() << "Missing first.preset";
        return;
    }

    EXPECT_EQ(first.preset->source, ref);
    first.preset->runs.push_back(0);
    EXPECT_FALSE(detach_text_style(first, *preset));
    EXPECT_TRUE(first.preset);
}

/// @brief Exercise the real mount through the prepared closure.
TEST_F(composition_fixture, text_style_streamed)
{
    assets::catalog_document draft;
    draft.space = ui_asset.id.space;
    const auto view = add(
        draft, assets::asset_type::ui, "view.xml",
        R"(<ui version="1"><element panel="leaf" id="title"><text-box preset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002" weight="500"/></element></ui>)");
    const auto style =
        add(draft, assets::asset_type::text_style, "style.xml",
            R"(<text-style version="1" name="Hero" size="36" weight="800" strike="true"/>)");
    streaming::catalog_streamer mount{jobs, assets::catalog::compile(std::move(draft)),
                                      std::move(backing)};
    const auto prepared = decoded_view(encoded_bytes(prepared_fixture(view, {mount})));
    ASSERT_EQ(prepared.dependencies.size(), 2U);
    EXPECT_EQ(prepared.dependencies.back().source, style);
    auto live = build_prepared(prepared, {mount});
    ASSERT_TRUE(live);
    const auto* field = live->input().find_text_box(live->find("title"));
    ASSERT_NE(field, nullptr);
    EXPECT_EQ(field->options().style.size, 36);
    EXPECT_EQ(field->options().style.weight, 500U);
    EXPECT_TRUE(field->options().style.strike);
}

/// @brief Capture only warning identities without retaining borrowed log views.
struct typography_log final : diagnostics::log_output
{
    bool style{}; ///< Missing preset warning.
    bool font{};  ///< Missing project font warning.

    /// @brief Ignore unstructured text in this structured warning probe.
    bool append(std::string_view) noexcept override
    {
        return true;
    }

    /// @brief Synchronous capture keeps no pending records.
    bool flush() noexcept override
    {
        return true;
    }

    /// @brief Match each missing asset by its persistent ordinal.
    bool record(const diagnostics::log_record& entry) noexcept override
    {
        if (entry.category == "ui.text" && entry.level == diagnostics::log_level::warning)
        {
            style |= entry.message.ends_with(":0000000000000012");
            font |= entry.message.ends_with(":0000000000000013");
        }

        return true;
    }
};

/// @brief A missing reference preserves authored values and editing policy.
TEST_F(composition_fixture, text_style_fallback)
{
    const auto source = parsed_document(
        {R"(<ui version="1"><element panel="leaf" id="title"><text-box preset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000012" font="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000013" read-only="true" size="26"/></element></ui>)"});
    auto output = std::make_shared<typography_log>();
    auto log = std::make_shared<diagnostics::logger>(
        diagnostics::logging_options{.asynchronous = false, .category_levels = {}}, output);
    auto live =
        instance::build(source, {.storage = *storage, .diagnostics = {.log = log, .profile = {}}});
    EXPECT_TRUE(output->style);
    EXPECT_TRUE(output->font);
    ASSERT_TRUE(live);
    const auto* field = live->input().find_text_box(live->find("title"));
    ASSERT_NE(field, nullptr);
    EXPECT_EQ(field->options().style.size, 26);
    EXPECT_TRUE(field->options().read_only);
    EXPECT_EQ(field->options().style.family, "Segoe UI");
}

/// @brief Invalid or ambiguous assets cannot replace an existing style.
TEST(text_style_preset, RejectsInvalidAssets)
{
    EXPECT_FALSE(parse_text_style_xml(R"(<text-style version="1" name=" "/>)"));
    EXPECT_FALSE(parse_text_style_xml(R"(<text-style version="1" name="Title" size="0"/>)"));
    EXPECT_FALSE(parse_text_style_xml(R"(<text-style version="1" name="Title" value="text"/>)"));
    EXPECT_FALSE(parse_text_style_xml(R"(<text-style version="2" name="Title"/>)"));
    EXPECT_FALSE(
        parse_text_style_xml(R"(<text-style version="1" name="Title"><run/></text-style>)"));
}
} // namespace atlas::ui_content::tests
