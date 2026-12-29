/** @file @brief Rich editing across scalar boundaries and prepared documents. */
#include "composition_fixture.hpp"
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <atlas/ui/layout_engine.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
namespace
{
using input::key;

/// @brief Two paragraphs with a styled supplementary scalar.
ui::text_box_options sample()
{
    ui::text_box_options options{.value = "A🙂B\nC", .multiline = true};
    auto& rich = options.rich.emplace();
    rich.runs.push_back({1, 4, {.size = 32}});
    rich.paragraphs = {{ui::paragraph_alignment::center, 8}, {ui::paragraph_alignment::end, 2}};
    return options;
}

/// @brief Inspect a rich fixture without unchecked optional access.
ui::rich_text styles(const std::optional<ui::rich_text>& format)
{
    EXPECT_TRUE(format.has_value());
    return format.value_or(ui::rich_text{});
}
} // namespace

/// @brief Ranges refer to complete UTF-8 scalars in normalized content.
TEST(rich_text, ValidatesBeforePublication)
{
    auto options = sample();
    EXPECT_TRUE(ui::valid_text_box(options));
    if (!options.rich)
    {
        FAIL() << "missing sample formatting";
        return;
    }

    auto& rich = *options.rich;
    rich.runs.front().length = 2;
    EXPECT_FALSE(ui::valid_text_box(options));
    rich.runs.front().length = 4;
    rich.runs.push_back({1, 4, {}});
    EXPECT_FALSE(ui::valid_text_box(options));
    rich.runs.pop_back();
    rich.paragraphs.pop_back();
    EXPECT_FALSE(ui::valid_text_box(options));
    ui::text_box field{sample()};
    field.key(key::a, false, true);
    EXPECT_FALSE(field.format({.size = 0}));
    EXPECT_EQ(field.edits(), 0U);
    EXPECT_EQ(field.entry().selection(), sample().value);
}

/// @brief Preedit replaces a selection transiently and typing inherits the left run.
TEST(rich_text, TracksCompositionAndRunEdges)
{
    ui::text_box field{sample()};
    field.key(key::home);
    field.key(key::right);
    field.key(key::right);
    ASSERT_TRUE(field.append(U'字'));
    EXPECT_EQ(styles(field.formatting()).runs.front().length, 7U);
    field.key(key::left, true);
    ASSERT_TRUE(field.compose("X"));
    EXPECT_EQ(styles(field.display_formatting()).runs.front().length, 5U);
    EXPECT_EQ(styles(field.formatting()).runs.front().length, 7U);
    field.key(key::escape);
    ASSERT_TRUE(field.insert("Z"));
    EXPECT_EQ(styles(field.formatting()).runs.front().length, 5U);
    field.key(key::backspace);
    EXPECT_EQ(styles(field.formatting()).runs.front().length, 4U);
}

/// @brief Selection changes, pending style and line splits share undo history.
TEST(rich_text, RestoresMixedSelectionsAndParagraphs)
{
    ui::text_box field{sample()};
    field.key(key::a, false, true);
    ASSERT_TRUE(field.format({.weight = 700}));
    ASSERT_EQ(styles(field.formatting()).runs.size(), 1U);
    EXPECT_EQ(styles(field.formatting()).runs.front().length, 8U);
    field.key(key::z, false, true);
    EXPECT_EQ(field.formatting(), sample().rich);
    field.key(key::y, false, true);
    EXPECT_EQ(styles(field.formatting()).runs.front().style.weight, 700U);
    field.key(key::home);
    ASSERT_TRUE(field.format({.italic = true}));
    ASSERT_TRUE(field.insert("x\n"));
    EXPECT_TRUE(styles(field.formatting()).runs.front().style.italic);
    ASSERT_EQ(styles(field.formatting()).paragraphs.size(), 3U);
    EXPECT_EQ(styles(field.formatting()).paragraphs[1].spacing, 8);
    ASSERT_TRUE(field.format_paragraph({ui::paragraph_alignment::start, 12}));
    field.key(key::backspace);
    EXPECT_EQ(styles(field.formatting()).paragraphs, styles(sample().rich).paragraphs);
    field.key(key::z, false, true);
    EXPECT_EQ(styles(field.formatting()).paragraphs[1].spacing, 12);
}

/// @brief A corrupt optional payload falls back to the matching Unicode text.
TEST(rich_text, TransfersStylesAndFallsBack)
{
    std::string plain, rich;
    input::text_clipboard clip;
    clip.read = [&]
    {
        return plain;
    };
    clip.read_formatted = [&]
    {
        return rich;
    };
    clip.write_formatted = [&](std::string_view text, std::string_view data)
    {
        plain = text;
        rich = data;
        return true;
    };
    ui::text_box source{sample()};
    source.key(key::a, false, true);
    source.key(key::c, false, true, clip);
    ASSERT_FALSE(rich.empty());
    ui::text_box target{{.multiline = true, .rich = ui::rich_text{}}};
    target.key(key::v, false, true, clip);
    EXPECT_EQ(target.formatting(), source.formatting());
    target.key(key::z, false, true);
    rich = "bad";
    target.key(key::v, false, true, clip);
    EXPECT_EQ(target.entry().value(), sample().value);
    EXPECT_TRUE(styles(target.formatting()).runs.empty());
}

/// @brief Mixed selections can be cut without losing either surviving edge.
TEST(rich_text, ClipsAndRebasesPartialTransfers)
{
    auto options = sample();
    ui::text_box field{options};
    field.key(key::home);
    field.key(key::right);
    field.key(key::right, true);
    field.key(key::right, true);
    std::string plain, rich;
    input::text_clipboard clip{[&]
                               {
                                   return plain;
                               },
                               {},
                               [&]
                               {
                                   return rich;
                               },
                               [&](std::string_view text, std::string_view companion)
                               {
                                   plain = text;
                                   rich = companion;
                                   return true;
                               }};
    field.key(key::x, false, true, clip);
    EXPECT_EQ(plain, "🙂B");
    EXPECT_EQ(field.entry().value(), "A\nC");
    EXPECT_TRUE(styles(field.formatting()).runs.empty());
    ui::text_box target{{.style = {.size = 20}, .rich = ui::rich_text{}}};
    target.key(key::v, false, true, clip);
    ASSERT_EQ(styles(target.formatting()).runs.size(), 2U);
    EXPECT_EQ(styles(target.formatting()).runs.front().start, 0U);
    EXPECT_EQ(styles(target.formatting()).runs.front().length, 4U);
    EXPECT_EQ(styles(target.formatting()).runs.back().style.size, 16);
    plain = "new";
    target.key(key::a, false, true);
    target.key(key::v, false, true, clip);
    EXPECT_EQ(target.entry().value(), "new");
    const auto inherited = styles(target.formatting());
    ASSERT_EQ(inherited.runs.size(), 1U);
    EXPECT_EQ(inherited.runs.front().length, 3U);
    EXPECT_EQ(inherited.runs.front().style.size, 32);
}

/// @brief Formatting-only commits restore appearance on Escape and respect policy.
TEST(rich_text, CommitsFormattingAndRespectsReadOnly)
{
    auto options = sample();
    ui::text_box field{options};
    field.key(key::a, false, true);
    ASSERT_TRUE(field.format({.underline = true}));
    field.commit();
    EXPECT_EQ(field.commits(), 1U);
    EXPECT_EQ(field.committed_formatting(), field.formatting());
    ASSERT_TRUE(field.format({.weight = 700}));
    field.key(key::escape);
    ASSERT_EQ(styles(field.formatting()).runs.size(), 1U);
    EXPECT_TRUE(styles(field.formatting()).runs.front().style.underline);
    options.read_only = true;
    ui::text_box locked{options};
    EXPECT_FALSE(locked.format({.weight = 700}));
    EXPECT_FALSE(locked.format_paragraph({}));
    EXPECT_FALSE(locked.insert("x"));
    EXPECT_EQ(locked.formatting(), options.rich);
    ui::text_box plain{{}};
    EXPECT_FALSE(plain.format({}));
}

/// @brief Reject invalid or ambiguous authored ranges at the document boundary.
TEST(rich_text, RejectsInvalidXml)
{
    for (const auto* body :
         {R"(<rich-text-box value="🙂"><run start="1" length="3"/></rich-text-box>)",
          R"(<rich-text-box value="a"><run start="0" length="0"/></rich-text-box>)",
          R"(<rich-text-box value="a"><run start="0" length="2"/></rich-text-box>)",
          R"(<rich-text-box value="a"><run start="0" length="1" fallback=""/></rich-text-box>)",
          R"(<rich-text-box><paragraph spacing="-1"/></rich-text-box>)",
          R"(<rich-text-box/><text-box/>)", R"(<text-box/><rich-text-box/>)",
          R"(<rich-text-box><unknown/></rich-text-box>)"})
    {
        const std::string xml =
            std::string{R"(<ui version="1"><element id="field" panel="leaf">)"} + body +
            "</element></ui>";
        EXPECT_FALSE(parse_xml({xml})) << body;
    }
}

/// @brief XML and prepared data agree with the accessible runtime value.
TEST_F(composition_fixture, rich_text_round_trip)
{
    const auto source = parsed_document(
        {R"(<ui version="1"><element id="field" panel="leaf" width="160" height="80"><rich-text-box value="A🙂B&#10;C" multiline="true" wrap="true" size="19"><run start="1" length="4" family="Arial" weight="700" red="0"/><paragraph alignment="center" spacing="8"/><paragraph alignment="end"/></rich-text-box></element></ui>)"});
    ASSERT_FALSE(source.elements.empty());
    const auto xml = write_xml(source);
    EXPECT_EQ(write_xml(parsed_document({xml})), xml);
    const assets::asset_ref ref{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::ui};
    prepared_view prepared{ref, source, {{ref, 1}}, {}, {}};
    const auto bytes = encoded_bytes(prepared);
    ASSERT_GT(bytes.size(), 5U);
    EXPECT_EQ(bytes[4], std::byte{20});
    const auto decoded = decoded_view(bytes);
    auto& box = prepared.view.elements.front().text_box;
    if (!box)
    {
        FAIL() << "missing text field";
        return;
    }

    auto& rich = box->options.rich;
    if (!rich)
    {
        FAIL() << "missing formatting";
        return;
    }

    ASSERT_EQ(rich->runs.size(), 1U);
    EXPECT_EQ(rich->runs.front().style.size, 19);
    EXPECT_EQ(rich->runs.front().style.color[0], 0);
    rich->runs.front().length = 1;
    EXPECT_FALSE(try_encode_prepared(prepared));
    rich.reset();
    const auto plain = encoded_bytes(prepared);
    ASSERT_GT(plain.size(), 5U);
    EXPECT_EQ(plain[4], std::byte{19});
    EXPECT_EQ(write_xml(decoded_view(plain).view), write_xml(prepared.view));
    EXPECT_EQ(write_xml(decoded.view), xml);
    auto view = instance::build(decoded.view, {*storage});
    ASSERT_TRUE(view);
    auto& session = view->input();
    view->tree().set_viewport({0, 0, 160, 80});
    const auto snapshot = view->tree().snapshot();
    ui::layout_engine layout{jobs.dispatcher()};
    int notifications = 0;
    ASSERT_TRUE(session.observe_text(
        [&](auto target, std::string_view, bool)
        {
            ++notifications;
            EXPECT_FALSE(session.format_text(target, {.size = 64}));
        }));
    ASSERT_TRUE(session.begin_frame(2, snapshot, layout.calculate(snapshot)));
    ASSERT_TRUE(session.focus(view->find("field")));
    ASSERT_TRUE(
        session.format_paragraph(view->find("field"), {ui::paragraph_alignment::center, 4}));
    ASSERT_TRUE(session.format_text(view->find("field"), {.size = 32}));
    ASSERT_TRUE(session.process(std::array{ui::input_event{ui::input_kind::text_input, {}, '!'}}));
    EXPECT_EQ(notifications, 2);
    const auto nodes = session.accessibility_nodes();
    ASSERT_EQ(nodes.size(), 1U);
    EXPECT_EQ(nodes.front().kind, accessibility::role::edit);
    EXPECT_EQ(nodes.front().value, "A🙂B\nC!");
    const auto* field = session.find_text_box(view->find("field"));
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->formatting());
    ASSERT_EQ(styles(field->formatting()).runs.size(), 2U);
    EXPECT_EQ(styles(field->formatting()).runs.back().style.size, 32);
    ASSERT_EQ(styles(field->formatting()).paragraphs.size(), 2U);
    EXPECT_EQ(styles(field->formatting()).paragraphs.back().spacing, 4);
}
} // namespace atlas::ui_content::tests
