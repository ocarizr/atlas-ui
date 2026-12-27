/** @file @brief Bounded collection generation preserves identity and publishes hosts atomically. */
#include <atlas/ui_content/item_generation.hpp>
#include <atlas/ui_mvvm/item_binding.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Reproducible collection with two independently sized logical records.
std::shared_ptr<mvvm::view_model> generation_model()
{
    return std::make_shared<mvvm::view_model>(mvvm::compile(
        {"items", {}, {}, {}, {{"records", {{"width", 1.0}}, {{7, {12.0}}, {8, {24.0}}}}}}));
}

/// @brief Fixed explicit cells retain empty identities independently from present record keys.
TEST(item_generation, FixedCapacityEmptyCellsAndReorder)
{
    ui::element_tree tree;
    const auto host = tree.create();
    tree.set_panel(host, ui::horizontal_layout{});
    ui::input_session input{tree};
    auto model = generation_model();
    const auto collection = model->description().collection("records");
    const auto binding = std::make_shared<ui_mvvm::item_binding>(
        model->description(), collection, ui_mvvm::binding_definition{"width", ui::property::width},
        0.0);
    generation_session session{tree, input};
    const auto id = session.add(host, model, collection,
                                {.create =
                                     [](entry_context& context)
                                 {
                                     context.name("child", context.tree().create(context.root()));
                                 },
                                 .refresh =
                                     [binding](entry_context& context)
                                 {
                                     const auto value =
                                         binding->read(context.source(), context.item());
                                     ASSERT_TRUE(value);
                                     context.set(context.root(), ui::property::width, *value);
                                 }},
                                {generation_capacity::fixed, 3, empty_cell_policy::explicit_cells});
    session.synchronize();
    const auto before = session.entries(id);
    ASSERT_EQ(before.size(), 3);
    const auto first = before[0];
    const auto second = before[1];
    const auto empty = before[2];
    EXPECT_FALSE(empty.item.has_value());
    EXPECT_EQ(tree.requested(first.root).width, 12.f);
    EXPECT_NE(session.find(first, "child"), session.find(second, "child"));
    model->begin_frame(1);
    const std::array edits{mvvm::collection_edit::move(*first.item, 1)};
    model->submit(collection, edits);
    model->flush();
    session.synchronize();
    EXPECT_EQ(session.entries(id)[0], second);
    EXPECT_EQ(session.entries(id)[1], first);
    EXPECT_EQ(session.entries(id)[2], empty);
    EXPECT_EQ(tree.first_child(host), second.root);
}

/// @brief A factory failure preserves every host and invalidates attempted completion tickets.
TEST(item_generation, AllHostsRollbackAndFailedTicketsStayStale)
{
    ui::element_tree tree;
    const auto first = tree.create();
    const auto second = tree.create();
    tree.set_panel(first, ui::vertical_layout{});
    tree.set_panel(second, ui::vertical_layout{});
    ui::input_session input{tree};
    auto model = generation_model();
    const auto slot = model->description().collection("records");
    generation_session session{tree, input};
    bool fail = true;
    entry_ticket attempted;
    const auto id = session.add(first, model, slot, {});
    (void)session.add(second, model, slot,
                      {.create = [&](entry_context& context)
                       {
                           attempted = context.ticket();
                           if (fail)
                           {
                               context.reject();
                           }
                       }});
    EXPECT_FALSE(session.synchronize());
    EXPECT_EQ(tree.size(), 2);
    EXPECT_TRUE(session.entries(id).empty());
    EXPECT_FALSE(session.accepts(attempted));
    const auto failed = attempted;
    fail = false;
    session.synchronize();
    EXPECT_EQ(tree.size(), 6);
    EXPECT_FALSE(session.accepts(failed));
    EXPECT_TRUE(session.accepts(attempted));
}
} // namespace atlas::ui_content::tests
