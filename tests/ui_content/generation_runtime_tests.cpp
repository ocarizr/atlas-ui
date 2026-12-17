/** @file @brief Authored, prepared and native widget generation share entry state and identity
 * rules. */
#include "generation_content_fixture.hpp"
#include <atlas/ui/layout_engine.hpp>
#include <thread>

namespace atlas::ui_content::tests
{
/// @brief Scope action triggers, samples and Lua handlers to a single placed widget.
TEST_F(generation_content_fixture, LocalAnimationTriggerAndLuaKeyStayInsideTheirPlacement)
{
    using namespace std::chrono_literals;
    auto widget = load(standalone_widget, {*storage});
    widget.models.push_back({"local", model_asset});
    widget.script = widget_behavior{{script_asset, "local"}};
    widget.animations.push_back({"enter",
                                 "Enter",
                                 {100ms,
                                  {{"icon", ui::property::opacity, {{0ms, 0.F}, {100ms, 1.F}}}},
                                  {{25ms, 1, "tick", animation_event_target::script}}},
                                 "local",
                                 "animate"});
    const auto schema = mvvm::compile({"inventory", {{"counter", std::int64_t{0}}}, {{"animate"}}});
    const std::array models{prepared_model_schema{model_asset, 1, &schema}};
    const std::array widgets{prepared_widget{standalone_widget, 1, &widget}};
    auto view = instance::build(load(standalone_view, {*storage}),
                                {.storage = *storage, .model_schemas = models, .widgets = widgets});
    const auto first = view->generated().entries(view->generation_host("first")).front();
    const auto second = view->generated().entries(view->generation_host("second")).front();
    auto& left = view->model(first, "local");
    auto& right = view->model(second, "local");
    view->begin_models(2);
    left.invoke(left.description().action("animate"));
    view->synchronize();
    view->advance_animation(50ms);
    view->tree().commands().begin_frame(2);
    view->dispatch_animation_events();
    view->synchronize();
    view->publish_animation();
    view->tree().apply(view->tree().commands().seal());
    EXPECT_FLOAT_EQ(view->tree().requested(view->find(first, "icon")).opacity, 0.5F);
    EXPECT_FLOAT_EQ(view->tree().requested(view->find(second, "icon")).opacity, 1.F);
    EXPECT_EQ(left.integer(left.description().field("counter")), 1);
    EXPECT_EQ(right.integer(right.description().field("counter")), 0);
}

/// @brief Mount ordinary widget references through XML and cooked source with isolated scopes.
TEST_F(generation_content_fixture, DirectWidgetPlacementsUseSeparateScopesAndCookedSources)
{
    const auto source = load(standalone_view, {*storage});
    EXPECT_EQ(load(standalone_view, {*storage}).elements.size(), 3U);
    EXPECT_EQ(parse_xml({write_xml(source)}).elements.size(), 3U);
    auto cooked = decode_prepared(encode_prepared(prepare_view(standalone_view, {*storage})));
    ASSERT_EQ(cooked.widgets.size(), 1U);
    EXPECT_EQ(cooked.widgets.front().source, standalone_widget);
    const std::array<staged_asset, 0> no_xml{};
    construction options{*storage};
    options.staged = no_xml;
    auto view = build_prepared(cooked, options);
    EXPECT_EQ(view->tree().size(), 7U);
    const auto first = view->tree().first_child(view->find("first"));
    const auto second = view->tree().first_child(view->find("second"));
    EXPECT_NE(first, second);
    EXPECT_EQ(view->tree().requested(first).width, 37.F);
    EXPECT_EQ(view->tree().requested(view->tree().first_child(second)).width, 12.F);
    EXPECT_THROW((void)view->find("icon"), std::out_of_range);
}

/// @brief A direct widget placement activates its behavior without a collection record.
TEST_F(generation_content_fixture, DirectWidgetPlacementsRouteThroughIndependentLocalModels)
{
    auto widget = load(standalone_widget, {*storage});
    widget.models.push_back({"local", model_asset});
    widget.script = widget_behavior{{script_asset, "local"}, {{"local", "changed", "tick"}}};
    const auto schema =
        mvvm::compile({"inventory", {{"counter", std::int64_t{0}}}, {}, {{"changed"}}});
    const std::array models{prepared_model_schema{model_asset, 1, &schema}};
    const std::array widgets{prepared_widget{standalone_widget, 1, &widget}};
    construction options{*storage};
    options.model_schemas = models;
    options.widgets = widgets;
    auto view = instance::build(load(standalone_view, {*storage}), options);
    EXPECT_EQ(view->scripts().inspect().instances, 2U);
    const auto first = view->generated().entries(view->generation_host("first")).front();
    const auto second = view->generated().entries(view->generation_host("second")).front();
    auto& left = view->model(first, "local");
    auto& right = view->model(second, "local");
    view->begin_models(2);
    left.emit(left.description().event("changed"));
    left.flush();
    EXPECT_EQ(left.integer(left.description().field("counter")), 1);
    EXPECT_EQ(right.integer(right.description().field("counter")), 0);
}

/// @brief Layout measurement realizes a bounded window identically through prepared/native data.
TEST_F(generation_content_fixture, VirtualViewportMeasurementPublishesVisibleWidgetInstances)
{
    auto cooked = prepare_view(menu_asset, {*storage});
    auto& host = cooked.view.elements[0];
    if (!host.generation)
    {
        FAIL() << "Missing generated host";
        return;
    }

    if (!host.generation)
    {
        FAIL() << "Missing generated host";
        return;
    }

    host.panel = ui::scroll_layout{};
    host.generation->policy.count = 1000;
    host.generation->policy.virtualization = generation_virtualization{.height = 20, .overscan = 1};
    cooked = decode_prepared(encode_prepared(cooked));
    auto view = build_prepared(cooked, {*storage});
    const auto id = view->generation_host("items");
    EXPECT_TRUE(view->generated().entries(id).empty());
    jobs::job_system workers{2};
    ui::layout_engine layout{workers.dispatcher()};
    auto geometry = layout.update(view->tree(), {0, 0, 100, 40});
    EXPECT_TRUE(view->measure_generated(geometry));
    EXPECT_EQ(view->generated().entries(id).size(), 3);
    EXPECT_EQ(view->generated().statistics(id).logical, 1000);
    EXPECT_EQ(view->generated().statistics(id).extent, 20000);
    geometry = layout.update(view->tree(), {0, 0, 100, 40});
    EXPECT_FALSE(view->measure_generated(geometry));
    EXPECT_EQ(view->tree().size(), 14);
}

namespace
{
/// @brief Observe nested generated subtrees without relying on physical slot numbers.
void expect_generated_entries(instance& view)
{
    const auto entries = view.generated().entries(view.generation_host("items"));
    ASSERT_EQ(entries.size(), 3);
    EXPECT_EQ(view.tree().size(), 10);
    EXPECT_EQ(view.tree().requested(view.find(entries[0], "card")).width, 12.f);
    EXPECT_EQ(view.tree().requested(view.find(entries[1], "card")).width, 24.f);
    EXPECT_EQ(view.tree().requested(view.find(entries[2], "card")).width, 20.f);
    EXPECT_FALSE(view.tree().requested(view.find(entries[2], "frame")).visible);
    EXPECT_NE(view.find(entries[0], "icon"), view.find(entries[1], "icon"));
}
} // namespace

/// @brief Every path realizes identical typed item data, including absent cells and nested
/// children.
TEST_F(generation_content_fixture, XmlPreparedAndNativeSourcesRealizeEquivalentEntries)
{
    auto interpreted = instance::build(load(menu_asset, {*storage}), {*storage});
    expect_generated_entries(*interpreted);
    const auto cooked = decode_prepared(encode_prepared(prepare_view(menu_asset, {*storage})));
    ASSERT_EQ(cooked.widgets.size(), 1);
    ASSERT_EQ(cooked.models.size(), 1);
    const std::array<staged_asset, 0> no_xml{};
    construction options{*storage};
    options.staged = no_xml;
    auto prepared = build_prepared(cooked, options);
    expect_generated_entries(*prepared);
    const std::array widgets{prepared_widget{widget_asset, 1, &cooked.widgets[0].value}};
    const std::array models{prepared_model_schema{model_asset, 1, &*cooked.models[0].value}};
    options.widgets = widgets;
    options.model_schemas = models;
    auto native = instance::build(cooked.view, options);
    expect_generated_entries(*native);
}

/// @brief Explicit reverse writes address the current item, and retired entry tickets admit no
/// edits.
TEST_F(generation_content_fixture, ItemUpdatesAndReverseWritesPreserveLiveEntryState)
{
    auto view = instance::build(load(menu_asset, {*storage}), {*storage});
    const auto host = view->generation_host("items");
    const auto entry = view->generated().entries(host)[0];
    view->begin_models(2);
    view->write_back(entry, "card", ui::property::width, 30.f);
    view->synchronize();
    view->synchronize_generated();
    EXPECT_EQ(view->generated().entries(host)[0], entry);
    EXPECT_EQ(view->tree().requested(entry.root).width, 30.f);
    auto& model = view->model("inventory");
    const auto collection = model.description().collection("records");
    const std::array remove{mvvm::collection_edit::remove(*entry.item)};
    model.submit(collection, remove);
    view->synchronize();
    view->synchronize_generated();
    EXPECT_FALSE(view->generated().accepts(entry));
    EXPECT_THROW(view->write_back(entry, "card", ui::property::width, 99.f), std::invalid_argument);
}

/// @brief Local fields and control state follow full item identity through reorder and reinsertion.
TEST_F(generation_content_fixture, LocalModelsRemainIsolatedAndReinsertionStartsFresh)
{
    auto cooked = prepare_view(menu_asset, {*storage});
    auto& widget = cooked.widgets[0].value;
    widget.models.push_back({"local_state", model_asset});
    widget.elements[0].properties.push_back({"local_state", {"alpha", ui::property::opacity}});
    auto view = build_prepared(cooked, {*storage});
    const auto host = view->generation_host("items");
    const auto first = view->generated().entries(host)[0];
    const auto second = view->generated().entries(host)[1];
    view->begin_models(2);
    auto& local = view->model(first, "local_state");
    local.set(local.description().field("counter"), std::int64_t{7});
    local.set(local.description().field("alpha"), 0.5);
    view->synchronize();
    view->synchronize_generated();
    EXPECT_EQ(view->tree().requested(first.root).opacity, 0.5f);
    EXPECT_EQ(view->tree().requested(second.root).opacity, 1.f);
    auto& source = view->model("inventory");
    const auto collection = source.description().collection("records");
    const std::array move{mvvm::collection_edit::move(*first.item, 1)};
    source.submit(collection, move);
    view->synchronize();
    view->synchronize_generated();
    EXPECT_EQ(view->generated().entries(host)[1], first);
    EXPECT_EQ(view->model(first, "local_state").integer(local.description().field("counter")), 7);
    if (!first.item)
    {
        FAIL() << "Expected present source entry";
        return;
    }

    const std::array replace{mvvm::collection_edit::remove(*first.item),
                             mvvm::collection_edit::insert(1, {first.item->key, {12.0, true}})};
    source.submit(collection, replace);
    view->synchronize();
    view->synchronize_generated();
    const auto fresh = view->generated().entries(host)[1];
    auto& new_local = view->model(fresh, "local_state");
    EXPECT_EQ(new_local.integer(new_local.description().field("counter")), 0);
    EXPECT_THROW((void)view->model(first, "local_state"), std::invalid_argument);
}

/// @brief Recycled scripted entries share one VM and release all old contexts after input cleanup.
TEST_F(generation_content_fixture, ScriptedEntriesShareVmAndRetireContexts)
{
    auto cooked = prepare_view(menu_asset, {*storage});
    auto& widget = cooked.widgets[0].value;
    widget.models.push_back({"local_state", model_asset});
    widget.elements[0].script = behavior{script_asset, "local_state"};
    cooked.dependencies.push_back({script_asset, 1});
    auto view = build_prepared(cooked, {*storage});
    const auto host = view->generation_host("items");
    const auto first = view->generated().entries(host)[0];
    const auto second = view->generated().entries(host)[1];
    ui::layout_engine layout{jobs.dispatcher()};
    view->begin_models(2);
    auto geometry = layout.update(view->tree(), {0, 0, 100, 100});
    view->input().begin_frame(2, view->tree().snapshot(), geometry);
    view->input().process({});
    view->input().tick();
    view->synchronize();
    view->input().late_tick();
    view->input().end_frame();
    view->tree().apply(view->tree().commands().seal());
    auto& local = view->model(first, "local_state");
    EXPECT_EQ(local.integer(local.description().field("counter")), 1);
    EXPECT_EQ(view->scripts().inspect().interpreters, 1);
    EXPECT_EQ(view->scripts().inspect().instances, 2);
    auto& source = view->model("inventory");
    const auto collection = source.description().collection("records");
    const std::array remove{mvvm::collection_edit::remove(*first.item),
                            mvvm::collection_edit::remove(*second.item)};
    source.submit(collection, remove);
    view->synchronize();
    view->synchronize_generated();
    view->begin_models(3);
    geometry = layout.update(view->tree(), {0, 0, 100, 100});
    view->input().begin_frame(3, view->tree().snapshot(), geometry);
    view->input().process({});
    view->input().tick();
    view->synchronize();
    view->input().late_tick();
    view->input().end_frame();
    view->tree().apply(view->tree().commands().seal());
    EXPECT_EQ(view->scripts().inspect().instances, 0);
    EXPECT_FALSE(view->generated().accepts(first));
}

/// @brief A late image callback cannot paint a new empty cell that reused the old physical slot.
TEST_F(generation_content_fixture, DelayedTextureCompletionRejectsRecycledEntryAndWrongStamp)
{
    auto cooked = prepare_view(menu_asset, {*storage});
    auto& widget = cooked.widgets[0].value;
    widget.elements.resize(1);
    widget.elements[0].texture = texture_asset;
    cooked.dependencies.push_back({texture_asset, 1});
    auto view = build_prepared(cooked, {*storage});
    const auto host = view->generation_host("items");
    const auto entry = view->generated().entries(host)[0];
    const auto stamp = storage->stamp(texture_asset);
    EXPECT_TRUE(view->accepts_texture(entry, "card", stamp, *storage));
    auto wrong = stamp;
    ++wrong.mount_generation;
    EXPECT_FALSE(view->accepts_texture(entry, "card", wrong, *storage));
    view->begin_models(2);
    auto& model = view->model("inventory");
    const auto collection = model.description().collection("records");
    const std::array remove{mvvm::collection_edit::remove(*entry.item)};
    model.submit(collection, remove);
    view->synchronize();
    view->synchronize_generated();
    const auto replacement = view->generated().entries(host)[1];
    EXPECT_EQ(replacement.root.index, entry.root.index);
    EXPECT_NE(replacement.root.generation, entry.root.generation);
    if (view->accepts_texture(entry, "card", stamp, *storage))
    {
        auto paint = view->tree().paint(replacement.root);
        paint.texture = 17;
        view->tree().set_paint(replacement.root, paint);
    }

    EXPECT_EQ(view->tree().paint(replacement.root).texture, 0);
}

/// @brief Nonblocking screen bootstrap must stage widgets and their composition dependencies too.
TEST_F(generation_content_fixture, StreamedFlowLoaderStagesEntryTemplates)
{
    auto loading = make_flow_loader({*storage})({menu_asset, {}, {}});
    std::unique_ptr<instance> view;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (!view && std::chrono::steady_clock::now() < deadline)
    {
        view = loading->poll();
        if (!view)
        {
            std::this_thread::yield();
        }
    }

    ASSERT_TRUE(view) << "generated screen bootstrap did not complete before its deadline";
    expect_generated_entries(*view);
}

/// @brief Immutable captures use prepared metadata and reject item reverse wiring before
/// realization.
TEST_F(generation_content_fixture, ImmutableCaptureOverrideRejectsReverseBindings)
{
    auto cooked = prepare_view(menu_asset, {*storage});
    mvvm::view_model source{*cooked.models[0].value};
    const auto collection = source.description().collection("records");
    const auto capture = source.capture(collection);
    const std::array overrides{immutable_collection_source{"inventory", "records", &capture}};
    construction options{*storage};
    options.immutable_collections = overrides;
    EXPECT_THROW((void)build_prepared(cooked, options), std::invalid_argument);
    cooked.widgets[0].value.elements[0].item_properties[0].binding.mode =
        ui_mvvm::binding_mode::one_way;
    auto view = build_prepared(cooked, options);
    expect_generated_entries(*view);
    source.begin_frame(1);
    const std::array remove{mvvm::collection_edit::remove(capture.item(0))};
    source.submit(collection, remove);
    source.flush();
    view->generated().replace(view->generation_host("items"), source.capture(collection));
    view->synchronize_generated();
    const auto entry = view->generated().entries(view->generation_host("items"))[0];
    if (!entry.item)
    {
        FAIL() << "Expected present immutable entry";
        return;
    }

    EXPECT_EQ(entry.item->key, 8);
    EXPECT_THROW(view->write_back(entry, "card", ui::property::width, 30.f), std::invalid_argument);
    EXPECT_EQ(source.capture(collection)
                  .number(*entry.item, source.description().item_field(collection, "width")),
              24.0);
}
} // namespace atlas::ui_content::tests
