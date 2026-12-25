/** @file @brief Strict UI document source and deterministic round trips. */
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <atlas/ui_content/document.hpp>
#include <atlas/ui_content/prepared.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Native prepared inputs receive the same checks as authored UI documents.
TEST(ui_document_xml, RejectsInvalidPreparedInlineStateBeforeEncoding)
{
    const assets::asset_ref ref{{assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23"), 1},
                                assets::asset_type::ui};
    prepared_view source{ref, {}, {{ref, 1}}, {}, {}};
    auto& root = source.view.elements.emplace_back();
    root.id = "root";
    root.paint.material = ui::material_style{.kind = ui::material_kind::shape};
    const auto encoded = try_encode_prepared(source);
    ASSERT_TRUE(encoded);

    root.paint.material->morph = 1.5F;
    EXPECT_FALSE(try_encode_prepared(source));
    root.paint.material->morph = 0;
    source.view.presentation.popup.dismiss_outside = true;
    EXPECT_FALSE(try_encode_prepared(source));
    source.view.presentation.popup.dismiss_outside = false;
    root.id.clear();
    EXPECT_FALSE(try_encode_prepared(source));
    root.id = "root";
    EXPECT_EQ(try_encode_prepared(source), encoded);
}

/// @brief A scroll viewport remains a typed container after an XML round trip.
TEST(ui_document_xml, RoundTripsScrollViewport)
{
    const auto source = parsed_document({R"(<ui version="1">
      <element id="viewport" panel="scroll" scroll-horizontal="true" scroll-y="75" width="100" height="50"/>
      <element id="content" parent="viewport" panel="vertical"/>
    </ui>)"});
    const auto xml = write_xml(source);
    EXPECT_NE(xml.find("panel=\"scroll\""), std::string::npos);
    EXPECT_EQ(write_xml(parsed_document({xml})), xml);
    const auto ref =
        assets::asset_ref{assets::parse_id("018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"),
                          assets::asset_type::ui};
    const prepared_view prepared{ref, source, {{ref, 1}}, {}, {}};
    const auto bytes = encoded_bytes(prepared);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 5U);
    EXPECT_EQ(write_xml(decoded_view(bytes).view), xml);
}

/// @brief Canonical XML preserves durable references and the order of children.
TEST(ui_document_xml, RoundTripsPersistentReferences)
{
    const auto source = parsed_document({R"(<ui version="1">
      <model name="hud" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"/>
      <element id="root" panel="canvas"/>
      <element id="icon" parent="root" panel="leaf" width="23">
        <paint fill="true" texture="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/>
        <bind model="hud" field="active" property="visible"/>
        <action model="hud" name="label">
          <arg type="text" value="Save &amp; &quot;close&quot;&#10;Next"/>
        </action>
      </element>
    </ui>)"});
    const auto xml = write_xml(source);
    const auto reopened = parsed_document({xml});
    ASSERT_EQ(reopened.elements.size(), 2U);
    EXPECT_EQ(reopened.elements[1].parent, "root");
    EXPECT_EQ(reopened.elements[1].texture, source.elements[1].texture);
    EXPECT_EQ(reopened.elements[1].requested.width, 23.f);
    EXPECT_EQ(std::get<std::string>(reopened.elements[1].actions[0].binding.arguments[0]),
              "Save & \"close\"\nNext");
    EXPECT_EQ(write_xml(reopened), xml);
}

/// @brief A document-owned Lua route survives visual root replacement and canonical save.
TEST(ui_document_xml, RoundTripsWidgetBehaviorIndependentlyOfVisualRoot)
{
    const auto xml = R"(<ui version="6" kind="ui">
      <model name="hud" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000001"/>
      <widget-behavior model="hud" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002">
        <event-route model="hud" event="changed" handler="on_changed"/>
      </widget-behavior>
      <element id="old_root"/>
    </ui>)";
    auto source = parsed_document({xml});
    source.elements.front().id = "new_root";
    const auto saved = write_xml(source);
    EXPECT_EQ(write_xml(parsed_document({saved})), saved);
    EXPECT_NE(saved.find("handler=\"on_changed\""), std::string::npos);
    EXPECT_NE(saved.find("id=\"new_root\""), std::string::npos);
    EXPECT_EQ(saved.find("old_root"), std::string::npos);
    const auto model = source.models.front().source;
    if (!source.script)
    {
        FAIL() << "Missing widget behavior in the version 6 document";
        return;
    }

    const auto script = source.script->script.source;
    const assets::asset_ref view{{model.id.space, 3}, assets::asset_type::ui};
    const auto prepared = encoded_bytes({view,
                                         source,
                                         {{model, 1}, {script, 1}, {view, 1}},
                                         {},
                                         {{model, mvvm::compile({"hud", {}, {}, {{"changed"}}})}}});
    EXPECT_EQ(std::to_integer<unsigned>(prepared.at(4)), 16U);
    EXPECT_EQ(write_xml(decoded_view(prepared).view), saved);
    EXPECT_FALSE(parse_xml({R"(<ui version="6" kind="ui"><element id="root">
      <widget-behavior model="hud" asset="018d0b95cf2673c6a0d7dd8ce5d29b23:0000000000000002"/>
    </element></ui>)"}));
}

/// @brief Unknown attributes, duplicate IDs and orphaned elements name their source.
TEST(ui_document_xml, RejectsMalformedAndUnresolvedSource)
{
    for (const auto* xml :
         {"<ui version='1'><element id='root' bad='1'/></ui>",
          "<ui version='1'><element id='root'/><element id='root' parent='root'/></ui>",
          "<ui version='1'><element id='root'/><element id='orphan' parent='bad'/></ui>",
          "<ui version='1'><element id='root&#0;suffix'/></ui>",
          "<ui version='1'><element id='root' opacity='nan'/></ui>",
          "<ui version='99'><element id='root'/></ui>",
          R"(<ui version='1'>
            <element id='root' panel='canvas'/>
            <element id='a' parent='root'><horizontal-boundary source='b'/></element>
            <element id='b' parent='root'><vertical-boundary source='a'/></element>
          </ui>)",
          "<ui version='1'><element id='root'></ui>"})
    {
        std::string reason;
        EXPECT_FALSE(parse_xml({xml, "dashboard.ui", &reason})) << xml;
        EXPECT_NE(reason.find("dashboard.ui"), std::string::npos);
    }
}
} // namespace atlas::ui_content::tests
