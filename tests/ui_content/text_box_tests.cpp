/** @file @brief Editable plain text serialization and validation. */
#include "composition_fixture.hpp"
#include "generation_content_fixture.hpp"
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <atlas/ui/layout_engine.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Text values and style survive both formats.
TEST(text_box_content, PreservesIndependentStyleAndUnicode)
{
    const auto source = parsed_document(
        {R"(<ui version="1"><element id="field" panel="leaf"><text-box value="東京🙂&#10;line" placeholder="Name" size="20" weight="600" multiline="true" wrap="true"/></element></ui>)"});
    const auto xml = write_xml(source);
    EXPECT_NE(xml.find("東京🙂"), xml.npos);
    ASSERT_FALSE(source.elements.empty());
    EXPECT_EQ(source.elements.front().text_box.value_or(text_box_definition{}).options.value,
              "東京🙂\nline");
    EXPECT_EQ(write_xml(parsed_document({xml})), xml);
    const assets::asset_ref ref{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::ui};
    const auto bytes = encoded_bytes(prepared_view{ref, source, {{ref, 1}}, {}, {}});
    EXPECT_EQ(write_xml(decoded_view(bytes).view), xml);
}

/// @brief Composition is transient and rejected edits retain selection and history.
TEST(text_box_input, IsolatesCompositionHistoryAndCancellation)
{
    ui::text_box_options options{.value = "a🙂"};
    ui::text_box first{options};
    ui::text_box second{options};
    first.key(input::key::left, true);
    EXPECT_EQ(first.entry().selection(), "🙂");
    EXPECT_FALSE(first.insert("\n"));
    EXPECT_TRUE(first.compose("漢"));
    EXPECT_EQ(first.display(), "a漢");
    EXPECT_EQ(first.entry().value(), options.value);
    first.key(input::key::escape);
    EXPECT_EQ(first.display(), options.value);
    EXPECT_TRUE(first.insert("日"));
    first.key(input::key::z, false, true);
    EXPECT_EQ(first.entry().value(), options.value);
    first.key(input::key::y, false, true);
    EXPECT_EQ(first.entry().value(), "a日");
    first.key(input::key::escape);
    EXPECT_EQ(first.entry().value(), options.value);
    EXPECT_EQ(second.entry().value(), options.value);
}

/// @brief Copy and paste retain Unicode and respect the read-only state.
TEST(text_box_input, ClipboardRespectsPolicy)
{
    std::string clip;
    input::text_clipboard transport{[&]
                                    {
                                        return clip;
                                    },
                                    [&](std::string_view value)
                                    {
                                        clip = value;
                                        return true;
                                    }};
    ui::text_box field{{.value = "λ", .read_only = true}};
    field.key(input::key::a, false, true);
    field.key(input::key::c, false, true, transport);
    EXPECT_EQ(clip, "λ");
    field.key(input::key::x, false, true, transport);
    EXPECT_EQ(field.entry().value(), "λ");
    ui::text_box target{{.multiline = true}};
    target.key(input::key::v, false, true, transport);
    EXPECT_EQ(target.entry().value(), "λ");
    EXPECT_TRUE(target.insert("\r\n字"));
    EXPECT_EQ(target.entry().value(), "λ\n字");
}

/// @brief Published semantics reflect the focused instance, including empty and disabled fields.
TEST_F(composition_fixture, text_box_routes_unicode_and_focus)
{
    const auto source = parsed_document(
        {R"(<ui version="1"><element id="field" width="160" height="32" panel="leaf"><text-box placeholder="Name"/></element></ui>)"});
    auto view = instance::build(source, {*storage});
    auto other = instance::build(source, {*storage});
    ASSERT_TRUE(view && other);
    auto& input = view->input();
    auto& tree = view->tree();
    const auto target = view->find("field");
    ui::layout_engine layout{jobs.dispatcher()};
    tree.set_viewport({0, 0, 160, 32});
    const auto snapshot = tree.snapshot();
    std::vector<bool> events;
    ASSERT_TRUE(input.observe_text(
        [&](auto handle, std::string_view text, bool commit)
        {
            EXPECT_EQ(handle, target);
            EXPECT_EQ(text, "🙂");
            events.push_back(commit);
        }));
    ASSERT_TRUE(input.begin_frame(2, snapshot, layout.calculate(snapshot)));
    ASSERT_TRUE(input.focus(target));
    const std::array packets{ui::input_event{ui::input_kind::text_input, {}, 0x1f642},
                             ui::input_event{ui::input_kind::key_down, {}, 13}};
    ASSERT_TRUE(input.process(packets));
    const auto nodes = input.accessibility_nodes();
    ASSERT_EQ(nodes.size(), 1U);
    EXPECT_EQ(nodes.front().kind, accessibility::role::edit);
    EXPECT_TRUE(nodes.front().focused);
    EXPECT_FALSE(nodes.front().read_only);
    EXPECT_EQ(nodes.front().value, "🙂");
    const auto* field = input.find_text_box(target);
    ASSERT_NE(field, nullptr);
    EXPECT_EQ(events, (std::vector<bool>{false, true}));
    EXPECT_EQ(field->commits(), 1U);
    EXPECT_EQ(field->edits(), 1U);
    EXPECT_EQ(field->committed(), "🙂");
    const auto* untouched = other->input().find_text_box(other->find("field"));
    ASSERT_NE(untouched, nullptr);
    EXPECT_EQ(untouched->display(), "Name");
    if (const auto& box = source.elements.front().text_box)
    {
        EXPECT_TRUE(box->options.value.empty());
    }
    else
    {
        ADD_FAILURE() << "missing field";
    }
}

/// @brief Reject inconsistent policy and content before constructing a tree.
TEST(text_box_content, RejectsAmbiguousOrInvalidFields)
{
    EXPECT_FALSE(parse_xml({R"(<ui version="1"><element id="field"><text-box/></element></ui>)"}));
    EXPECT_FALSE(parse_xml(
        {R"(<ui version="1"><element panel="leaf" id="field" text="caption"><text-box/></element></ui>)"}));
    EXPECT_FALSE(parse_xml(
        {R"(<ui version="1"><element panel="leaf" id="field"><text-box size="0"/></element></ui>)"}));
    EXPECT_FALSE(parse_xml(
        {R"(<ui version="1"><element panel="leaf" id="field"><text-box wrap="true"/></element></ui>)"}));
}

/// @brief Project fonts participate in the exact prepared dependency closure.
TEST(text_box_content, RequiresTypedFontDependency)
{
    const auto source = parsed_document(
        {R"(<ui version="1"><element panel="leaf" id="field"><text-box font="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/></element></ui>)"});
    const assets::asset_ref ref{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::ui};
    prepared_view view{ref, source, {{ref, 1}}, {}, {}};
    EXPECT_FALSE(try_encode_prepared(view));
    ASSERT_FALSE(source.elements.empty());
    const auto font = source.elements.front().text_box.value_or(text_box_definition{}).font;
    if (!font)
    {
        FAIL() << "expected a project font";
        return;
    }

    EXPECT_EQ(font->type, assets::asset_type::font);
    view.dependencies.push_back({*font, 2});
    EXPECT_EQ(write_xml(decoded_view(encoded_bytes(view)).view), write_xml(source));
}

/// @brief Two placements share one authored definition and no edit state.
TEST_F(generation_content_fixture, text_box_widget_placements)
{
    auto widget = loaded_document(standalone_widget, {*storage});
    widget.elements.back().text_box.emplace().options.value = "A";
    const std::array widgets{prepared_widget{standalone_widget, 1, &widget}};
    auto view = instance::build(loaded_document(standalone_view, {*storage}),
                                {.storage = *storage, .widgets = widgets});
    ASSERT_TRUE(view);
    const auto field = [&](const char* name)
    {
        const auto host = view->try_generation_host(name).value_or(SIZE_MAX);
        const auto ticket = view->try_generated()->entries(host).front();
        return view->input().find_text_box(view->find(ticket, "icon"));
    };
    const auto* first = field("first");
    const auto* second = field("second");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);
    EXPECT_EQ(first->display(), "A");
}

/// @brief Disabled fields decline input and failed clipboard transfer never deletes a selection.
TEST(text_box_input, PreservesDraftOnFailure)
{
    ui::text_box disabled{{.value = "old", .disabled = true}};
    EXPECT_FALSE(disabled.insert("new"));
    EXPECT_FALSE(disabled.key(input::key::backspace));
    EXPECT_EQ(disabled.display(), "old");
    ui::text_box field{{.value = "old"}};
    field.key(input::key::a, false, true);
    field.key(input::key::x, false, true,
              {{},
               [](std::string_view)
               {
                   return false;
               }});
    EXPECT_FALSE(field.insert(std::string(4097, 'a')));
    EXPECT_FALSE(field.insert("\xff"));
    EXPECT_EQ(field.entry().selection(), "old");
    EXPECT_EQ(field.edits(), 0U);
}
} // namespace atlas::ui_content::tests
