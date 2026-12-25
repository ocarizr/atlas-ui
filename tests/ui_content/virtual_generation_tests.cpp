/** @file @brief Virtual generation admits visible nested entries without realizing the source. */
#include <atlas/ui_content/item_generation.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Deterministic typed extents and widths use ordinary immutable collection records.
std::shared_ptr<mvvm::view_model> virtual_generation_model(std::size_t count)
{
    mvvm::definition source{"virtual_items", {}, {}, {}, {{"records", {{"height", 10.0}}, {}}}};
    for (std::size_t i = 0; i < count; ++i)
    {
        source.collections.front().items.push_back({i + 1, {10.0}});
    }

    return std::make_shared<mvvm::view_model>(mvvm::compile(source));
}

/// @brief Scroll and resize retain intersecting insertion identities and retire evicted tickets.
TEST(virtual_generation, BoundsRealizationAndRetainsIntersectingEntries)
{
    auto model = virtual_generation_model(100);
    const auto collection = model->description().collection("records");
    ui::element_tree tree{{.max_elements = 64}};
    const auto viewport = tree.create();
    tree.set_panel(viewport, ui::scroll_layout{});
    ui::input_session input{tree, {.max_nodes = 64, .max_bindings = 64}};
    generation_session session{tree, input, {.max_cells = 6}};
    generation_policy policy;
    policy.virtualization = generation_virtualization{.height = 10, .overscan = 1};
    const auto host = session.add(viewport, model, collection,
                                  {.create =
                                       [](entry_context& context)
                                   {
                                       context.name("child", context.tree().create(context.root()));
                                   }},
                                  policy);
    session.set_viewport(host, {.height = 30});
    ASSERT_TRUE(session.synchronize());
    ASSERT_EQ(session.entries(host).size(), 4);
    EXPECT_EQ(session.statistics(host).logical, 100);
    EXPECT_EQ(session.statistics(host).extent, 1000);
    EXPECT_EQ(tree.size(), 14);
    const auto evicted = session.entries(host)[0];
    const auto retained = session.entries(host)[1];
    auto scroll = std::get<ui::scroll_layout>(tree.panel(viewport));
    scroll.offset.y = 20;
    tree.set_panel(viewport, scroll);
    ASSERT_TRUE(session.synchronize());
    ASSERT_EQ(session.entries(host).size(), 5);
    EXPECT_EQ(session.statistics(host).first, 1);
    EXPECT_EQ(session.entries(host)[0], retained);
    EXPECT_FALSE(session.accepts(evicted));
    session.set_viewport(host, {.height = 0});
    ASSERT_TRUE(session.synchronize());
    EXPECT_TRUE(session.entries(host).empty());
    EXPECT_EQ(tree.size(), 2);
    EXPECT_EQ(session.statistics(host).logical, 100);
}

/// @brief Complete logical extent includes explicit absence without fabricating source records.
TEST(virtual_generation, VariableExtentsAndEmptyCellsRemainExplicit)
{
    auto model = virtual_generation_model(3);
    const auto collection = model->description().collection("records");
    const auto field = model->description().item_field(collection, "height");
    model->begin_frame(1);
    const auto source = model->capture(collection);
    const std::array edits{mvvm::collection_edit::set(source.item(1), field, 20.0),
                           mvvm::collection_edit::set(source.item(2), field, 5.0)};
    model->submit(collection, edits);
    model->flush();
    ui::element_tree tree{{.max_elements = 32}};
    const auto viewport = tree.create();
    tree.set_panel(viewport, ui::scroll_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input, {.max_cells = 4}};
    generation_policy policy{generation_capacity::fixed, 5, empty_cell_policy::explicit_cells};
    policy.virtualization =
        generation_virtualization{.height_field = "height", .empty_height = 12, .overscan = 0};
    const auto host = session.add(viewport, model, collection, {}, policy);
    session.set_viewport(host, {.height = 25});
    ASSERT_TRUE(session.synchronize());
    EXPECT_EQ(session.statistics(host).extent, 59);
    EXPECT_EQ(session.entries(host).size(), 2);
    auto scroll = std::get<ui::scroll_layout>(tree.panel(viewport));
    scroll.offset.y = 30;
    tree.set_panel(viewport, scroll);
    ASSERT_TRUE(session.synchronize());
    ASSERT_EQ(session.entries(host).size(), 3);
    EXPECT_TRUE(session.entries(host)[0].item);
    EXPECT_FALSE(session.entries(host)[1].item);
    EXPECT_EQ(session.entries(host)[1].empty_slot, 3);
    EXPECT_FALSE(session.entries(host)[2].item);
    EXPECT_EQ(session.entries(host)[2].empty_slot, 4);
    const auto ticket = session.entries(host)[0];
    const std::array invalid{mvvm::collection_edit::set(source.item(0), field, 0.0)};
    model->submit(collection, invalid);
    model->flush();
    EXPECT_FALSE(session.synchronize());
    EXPECT_EQ(session.entries(host)[0], ticket);
    EXPECT_EQ(session.statistics(host).extent, 59);
}

/// @brief Failed realization in a later host leaves every earlier host on its old window.
TEST(virtual_generation, SharedPublicationRollsBackAllHostsAndCanRetry)
{
    auto model = virtual_generation_model(100);
    const auto collection = model->description().collection("records");
    ui::element_tree tree;
    const auto first = tree.create();
    const auto second = tree.create();
    tree.set_panel(first, ui::scroll_layout{});
    tree.set_panel(second, ui::scroll_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input, {.max_cells = 8}};
    generation_policy policy;
    policy.virtualization = generation_virtualization{.height = 10, .overscan = 0};
    bool fail = false;
    const auto a = session.add(first, model, collection, {}, policy);
    const auto b = session.add(second, model, collection,
                               {.create =
                                    [&fail](entry_context& context)
                                {
                                    if (fail)
                                    {
                                        context.reject();
                                    }
                                }},
                               policy);
    session.set_viewport(a, {.height = 20});
    session.set_viewport(b, {.height = 20});
    ASSERT_TRUE(session.synchronize());
    const auto original = session.entries(a)[0];
    session.select(a, *original.item, true);
    for (const auto viewport : {first, second})
    {
        auto scroll = std::get<ui::scroll_layout>(tree.panel(viewport));
        scroll.offset.y = 50;
        tree.set_panel(viewport, scroll);
    }

    fail = true;
    EXPECT_FALSE(session.synchronize());
    EXPECT_EQ(session.entries(a)[0], original);
    EXPECT_EQ(session.statistics(a).first, 0);
    EXPECT_EQ(session.statistics(b).first, 0);
    EXPECT_EQ(tree.size(), 12);
    fail = false;
    ASSERT_TRUE(session.synchronize());
    EXPECT_EQ(session.statistics(a).first, 5);
    EXPECT_EQ(session.statistics(b).first, 5);
    EXPECT_FALSE(session.accepts(original));
    EXPECT_TRUE(session.selected(a, *original.item));
    EXPECT_FALSE(session.request_focus(a, {}));
    session.set_viewport(a, {.height = 0});
    session.set_viewport(b, {.height = 0});
    ASSERT_TRUE(session.synchronize());
    EXPECT_EQ(tree.size(), 4);
}
} // namespace atlas::ui_content::tests
