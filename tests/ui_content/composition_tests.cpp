/** @file @brief Streamed, interpreted, and generated authored UI composition. */
#include "composition_fixture.hpp"
#include "prepared_support.hpp"
#include "xml_support.hpp"
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_content/prepared.hpp>

namespace atlas::ui_content::tests
{
/// @brief Prepared construction retains the authored view and catalog revisions.
TEST_F(composition_fixture, ComposesTheSameViewFromPreparedBytes)
{
    const construction options{*storage};
    const auto cooked = prepared_fixture(ui_asset, options);
    const auto bytes = encoded_bytes(cooked);
    const auto rebuilt = decoded_view(bytes);
    ASSERT_EQ(rebuilt.models.size(), 1U);
    EXPECT_EQ(rebuilt.models.front().source, vm_asset);
    EXPECT_EQ(write_xml(rebuilt.view), write_xml(loaded_document(ui_asset, options)));
    EXPECT_EQ(encoded_bytes(rebuilt), bytes);
    const auto view = build_prepared(rebuilt, options);
    EXPECT_EQ(view->texture("sibling"), instance::build(cooked.view, options)->texture("sibling"));
}

/// @brief Embedded collection schemas require v12 and survive prepared runtime construction.
TEST_F(composition_fixture, PreparedModelsRetainTypedCollections)
{
    auto cooked = prepared_fixture(ui_asset, {*storage});
    ASSERT_EQ(cooked.models.size(), 1);
    const auto& schema = cooked.models[0].value;
    if (!schema.has_value())
    {
        ADD_FAILURE() << "Missing prepared model schema";
        return;
    }

    auto definition = schema->describe();
    definition.collections.push_back(
        {"prepared_items", {{"count", std::int64_t{0}}}, {{42, {std::int64_t{7}}}}});
    cooked.models[0].value = mvvm::compile(definition);
    const auto bytes = encoded_bytes(cooked);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 12U);
    const auto rebuilt = decoded_view(bytes);
    EXPECT_EQ(encoded_bytes(rebuilt), bytes);
    auto view = build_prepared(rebuilt, {*storage});
    const auto& model = *view->try_model("hud");
    const auto slot = model.description().collection("prepared_items");
    const auto captured = model.capture(slot);
    ASSERT_EQ(captured.size(), 1);
    EXPECT_EQ(captured.item(0).key, 42);
    EXPECT_EQ(captured.integer(captured.item(0), model.description().item_field(slot, "count")), 7);
}

/// @brief Scalar-only models retain the v2 layout and decode without a collection table.
TEST_F(composition_fixture, ScalarPreparedModelsRetainVersionTwoCompatibility)
{
    auto cooked = prepared_fixture(ui_asset, {*storage});
    ASSERT_EQ(cooked.models.size(), 1);
    const auto& schema = cooked.models[0].value;
    if (!schema.has_value())
    {
        ADD_FAILURE() << "Missing prepared model schema";
        return;
    }

    auto definition = schema->describe();
    definition.collections.clear();
    cooked.models[0].value = mvvm::compile(definition);
    const auto bytes = encoded_bytes(cooked);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 2U);
    const auto rebuilt = decoded_view(bytes);
    ASSERT_EQ(rebuilt.models.size(), 1);
    const auto& rebuilt_schema = rebuilt.models[0].value;
    if (!rebuilt_schema.has_value())
    {
        ADD_FAILURE() << "Missing decoded model schema";
        return;
    }

    EXPECT_TRUE(rebuilt_schema->describe().collections.empty());
    EXPECT_EQ(encoded_bytes(rebuilt), bytes);
    auto view = build_prepared(rebuilt, {*storage});
    EXPECT_EQ(view->try_model("hud")->integer(view->try_model("hud")->description().field("xp")),
              7);
}

/// @brief Text follows its model in prepared runtime content and preserves the authored caption.
TEST_F(composition_fixture, PreparedTextBindingPublishesUpdatesAndKeepsTheLiteral)
{
    auto cooked = prepared_fixture(ui_asset, {*storage});
    auto& model = cooked.models.front();
    if (!model.value)
    {
        FAIL() << "Missing prepared model schema";
        return;
    }

    auto definition = model.value->describe();
    definition.fields.push_back({"caption", std::string{"Initial"}});
    model.value = mvvm::compile(definition);
    auto& root = cooked.view.elements.front();
    root.caption = "Authored";
    root.properties.push_back({"hud", {"caption", ui::property::text}});
    const auto bytes = encoded_bytes(cooked);
    EXPECT_EQ(std::to_integer<unsigned>(bytes.at(4)), 17U);
    const auto prepared = decoded_view(bytes);
    EXPECT_EQ(write_xml(prepared.view), write_xml(cooked.view));
    const auto live = build_prepared(prepared, {*storage});
    auto& tree = live->tree();
    const auto target = live->find(root.id);
    EXPECT_EQ(tree.text(target), "Authored");

    live->begin_models(2);
    tree.commands().begin_frame(2);
    live->synchronize();
    tree.apply(tree.commands().seal());
    EXPECT_EQ(tree.text(target), "Initial");

    auto& instance_model = *live->try_model("hud");
    const auto slot = instance_model.description().field("caption");
    live->begin_models(3);
    tree.commands().begin_frame(3);
    instance_model.set(slot, std::string{});
    live->synchronize();
    tree.apply(tree.commands().seal());
    EXPECT_TRUE(tree.text(target).empty());
    EXPECT_EQ(prepared.view.elements.front().caption, "Authored");
    EXPECT_FALSE(live->write_back(root.id, ui::property::text, {}));
}

/// @brief Corruption and unsupported envelopes never reach the runtime constructor.
TEST_F(composition_fixture, PreparedBytesRejectCorruptionAndUnsupportedVersion)
{
    const auto bytes = encoded_bytes(prepared_fixture(ui_asset, {*storage}));
    auto changed = bytes;
    changed.at(4) = std::byte{255};
    EXPECT_FALSE(try_decode_prepared(changed).has_value());
    changed = bytes;
    changed.back() ^= std::byte{1};
    EXPECT_FALSE(try_decode_prepared(changed).has_value());
    EXPECT_FALSE(try_decode_prepared(std::span{bytes}.first(bytes.size() - 1)).has_value());
    changed = bytes;
    changed.push_back(std::byte{0});
    EXPECT_FALSE(try_decode_prepared(changed).has_value());
}

namespace
{
/// @brief Record the authored action's exact payload during model synchronization.
class action_probe final : public mvvm::observer
{
  public:
    /// @brief Observe the action after the owner publishes the model queue.
    bool on_notify(const mvvm::notification& note, mvvm::view_model&) override
    {
        amount = std::get<std::int64_t>(note.arguments.front());
        return true;
    }

    std::int64_t amount = 0; ///< Last action payload.
};

/// @brief Use the normal owner-frame phases and the same layout/command contracts.
void exercise(instance& ui, jobs::job_system& jobs)
{
    auto& model = *ui.try_model("hud");
    auto& second = *ui.try_model("secondary");
    auto action = std::make_shared<action_probe>();
    (void)model.subscribe(model.description().action("gain"), action);
    ui::layout_engine layout{jobs.dispatcher()};
    const auto geometry = layout.update(ui.tree(), {0, 0, 160, 100});
    const auto button = ui.find("button");
    const auto sibling = ui.find("sibling");
    const auto button_geometry = ui.tree().computed(button);
    const auto sibling_geometry = ui.tree().computed(sibling);
    EXPECT_EQ(button_geometry.value_or(ui::layout_geometry{}).bounds.x, 8.f);
    EXPECT_EQ(sibling_geometry.value_or(ui::layout_geometry{}).bounds.x, 62.f);
    ui.begin_models(2);
    ui.input().begin_frame(2, ui.tree().snapshot(), geometry);
    ui.input().process({});
    ui.input().tick();
    ui.write_back("button", ui::property::visible, false);
    ui.synchronize();
    ui.tree().apply(ui.tree().commands().seal());
    EXPECT_FALSE(ui.tree().requested(button).visible);
    EXPECT_EQ(model.integer(model.description().field("xp")), 8);
    EXPECT_EQ(second.integer(second.description().field("xp")), 8);
    EXPECT_EQ(action->amount, 17);
    EXPECT_EQ(ui.scripts().inspect().interpreters, 1U);
    EXPECT_EQ(ui.scripts().inspect().instances, 2U);
    ui.input().late_tick();
    ui.input().end_frame();
}
} // namespace

/// @brief Source and generated model forms drive the same authored tree and bindings.
TEST_F(composition_fixture, StreamedAndGeneratedModelsHaveEquivalentWiring)
{
    const auto document = loaded_document(ui_asset, {*storage});
    const auto bytes = write_xml(document);
    auto interpreted = instance::build(parsed_document({bytes}), {*storage});
    const std::array factories{prepared_model{vm_asset, 1, generated::make_ui_content_fixture}};
    auto prepared = instance::build(document, {*storage, factories});
    const auto binary = decoded_view(encoded_bytes(prepared_fixture(ui_asset, {*storage})));
    auto cooked = build_prepared(binary, {*storage});
    EXPECT_NE(interpreted->find("button"), prepared->find("button"));
    EXPECT_EQ(prepared->texture("button"), texture_asset);
    exercise(*interpreted, jobs);
    exercise(*prepared, jobs);
    exercise(*cooked, jobs);
}

/// @brief The whole-widget script receives its local Event without an input handler on the root.
TEST_F(composition_fixture, WidgetBehaviorRoutesAreLocalToEachComposedInstance)
{
    auto source = loaded_document(ui_asset, {*storage});
    for (auto& element : source.elements)
    {
        element.script.reset();
    }

    source.script = widget_behavior{{script_asset, "hud"}, {{"hud", "closed", "tick"}}};
    auto first = instance::build(source, {*storage});
    auto sibling = instance::build(source, {*storage});
    first->begin_models(2);
    sibling->begin_models(2);
    auto& emitter = *first->try_model("hud");
    emitter.emit(emitter.description().event("closed"));
    emitter.flush();
    EXPECT_EQ(emitter.integer(emitter.description().field("xp")), 8);
    auto& other = *sibling->try_model("hud");
    EXPECT_EQ(other.integer(other.description().field("xp")), 7);

    source.script->events.front().handler = "unregistered";
    EXPECT_FALSE(instance::build(source, {*storage}));
    ui_content::construction design{*storage};
    design.activate_widget_behavior = false;
    EXPECT_TRUE(instance::build(source, design));
}

/// @brief Removing a live element never redirects its authored ID to another slot.
TEST_F(composition_fixture, RemovedElementDoesNotResolveAfterReplacement)
{
    auto composed = instance::build(loaded_document(ui_asset, {*storage}), {*storage});
    composed->tree().remove(composed->find("sibling"));
    (void)composed->tree().create(composed->find("root"));
    EXPECT_EQ(composed->find("sibling").generation, 0U);
}

/// @brief Retiring an instance cancels its native work without exposing old results to its
/// replacement.
TEST_F(composition_fixture, ReplacementRetiresOldBehaviorWork)
{
    const auto source = loaded_document(ui_asset, {*storage});
    auto active = instance::build(source, {*storage});
    exercise(*active, jobs);
    auto requests = active->scripts().take_requests();
    ASSERT_EQ(requests.size(), 1U);
    auto replacement = instance::build(source, {*storage});
    active.reset();
    for (const auto& request : requests)
    {
        EXPECT_TRUE(request.work.cancellation.stop_requested());
        EXPECT_FALSE(request.work.complete({}));
    }

    EXPECT_EQ(replacement->scripts().inspect().instances, 2U);
}
} // namespace atlas::ui_content::tests
