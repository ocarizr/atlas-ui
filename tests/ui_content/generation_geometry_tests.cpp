/** @file @brief Generated entries use ordinary geometry and preserve focused child identity. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_content/item_generation.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
namespace
{
/// @brief Each host policy compares against its own explicitly authored equivalent.
class generation_geometry_test : public testing::TestWithParam<int>
{
};

/// @brief Select the existing stack/grid implementation without introducing a generation layout.
ui::panel_layout generation_panel(int kind)
{
    if (kind == 0)
    {
        return ui::vertical_layout{};
    }

    if (kind == 1)
    {
        return ui::horizontal_layout{};
    }

    return ui::grid_layout{};
}
} // namespace

/// @brief Unequal entry extents produce identical ordinary layout in each supported host policy.
TEST_P(generation_geometry_test, MatchesAuthoredHeterogeneousGeometry)
{
    jobs::job_system jobs{2};
    ui::layout_engine layout{jobs.dispatcher()};
    const auto schema =
        mvvm::compile({"items",
                       {},
                       {},
                       {},
                       {{"records", {{"width", 1.0}}, {{1, {12.0}}, {2, {25.0}}, {3, {18.0}}}}}});
    auto model = std::make_shared<mvvm::view_model>(schema);
    const auto collection = schema.collection("records");
    const auto field = schema.item_field(collection, "width");
    ui::element_tree generated;
    ui::element_tree authored;
    const auto generated_root = generated.create();
    const auto authored_root = authored.create();
    generated.set_panel(generated_root, generation_panel(GetParam()));
    authored.set_panel(authored_root, generation_panel(GetParam()));
    generated.set_viewport({0, 0, 100, 100});
    authored.set_viewport({0, 0, 100, 100});
    ui::input_session input{generated};
    generation_session session{generated, input};
    const auto host = session.add(generated_root, model, collection,
                                  {.refresh = [field](entry_context& context)
                                   {
                                       auto style = context.tree().layout(context.root());
                                       const auto extent =
                                           context.source().number(*context.item(), field);
                                       ASSERT_TRUE(extent.has_value());
                                       style.intrinsic = {static_cast<float>(*extent), 10};
                                       context.tree().set_layout(context.root(), style);
                                   }});
    ASSERT_TRUE(session.synchronize());
    const auto source = model->capture(collection);
    std::vector<ui::element_handle> reference;
    for (std::size_t i = 0; i < source.size(); ++i)
    {
        const auto target = authored.create(authored_root);
        auto style = authored.layout(target);
        const auto extent = source.number(source.item(i), field);
        ASSERT_TRUE(extent.has_value());
        style.intrinsic = {static_cast<float>(*extent), 10};
        authored.set_layout(target, style);
        reference.push_back(target);
    }

    const auto actual = layout.calculate(generated.snapshot());
    const auto expected = layout.calculate(authored.snapshot());
    for (std::size_t i = 0; i < reference.size(); ++i)
    {
        const auto a = actual.find(session.entries(host)[i].root);
        const auto b = expected.find(reference[i]);
        if (!a || !b)
        {
            FAIL() << "Missing cell geometry";
            return;
        }

        EXPECT_EQ(a.value().bounds, b.value().bounds);
    }
}

INSTANTIATE_TEST_SUITE_P(Hosts, generation_geometry_test, testing::Values(0, 1, 2),
                         [](const testing::TestParamInfo<int>& info)
                         {
                             return info.param == 0   ? "Vertical"
                                    : info.param == 1 ? "Horizontal"
                                                      : "Grid";
                         });

/// @brief Reorder keeps a child focused; removing that item restores focus at its old index.
TEST(item_generation_focus, RetainsChildFocusAndFallsBackAfterRemoval)
{
    jobs::job_system jobs{2};
    ui::layout_engine layout{jobs.dispatcher()};
    const auto schema = mvvm::compile(
        {"items", {}, {}, {}, {{"records", {{"value", false}}, {{1, {true}}, {2, {false}}}}}});
    auto model = std::make_shared<mvvm::view_model>(schema);
    const auto collection = schema.collection("records");
    ui::element_tree tree;
    const auto root = tree.create();
    tree.set_panel(root, ui::vertical_layout{});
    tree.set_viewport({0, 0, 100, 100});
    ui::input_session input{tree};
    generation_session session{tree, input};
    const auto host = session.add(root, model, collection,
                                  {.create = [](entry_context& context)
                                   {
                                       auto style = context.tree().layout(context.root());
                                       style.intrinsic = {20, 20};
                                       context.tree().set_layout(context.root(), style);
                                       const auto child = context.tree().create(context.root());
                                       context.tree().set_layout(child, style);
                                       context.name("button", child);
                                       context.bind(child, {}, {true, true, true});
                                   }});
    ASSERT_TRUE(session.synchronize());
    const auto ticket = session.entries(host)[0];
    const auto child = session.find(ticket, "button");
    auto snapshot = tree.snapshot();
    input.begin_frame(1, snapshot, layout.calculate(snapshot));
    input.focus(child);
    input.process({});
    input.tick();
    input.late_tick();
    input.end_frame();
    tree.apply(tree.commands().seal());
    model->begin_frame(1);
    const std::array move{mvvm::collection_edit::move(*ticket.item, 1)};
    model->submit(collection, move);
    model->flush();
    ASSERT_TRUE(session.synchronize());
    EXPECT_EQ(input.focused(), child);
    const auto fallback = session.entries(host)[0].root;
    const std::array remove{mvvm::collection_edit::remove(*ticket.item)};
    model->submit(collection, remove);
    model->flush();
    ASSERT_TRUE(session.synchronize());
    // A premature restoration must leave the fallback pending for an open input frame.
    session.restore_focus();
    snapshot = tree.snapshot();
    input.begin_frame(2, snapshot, layout.calculate(snapshot));
    session.restore_focus();
    EXPECT_EQ(input.focused(), fallback);
    input.process({});
    input.tick();
    input.late_tick();
    input.end_frame();
    tree.apply(tree.commands().seal());
}
} // namespace atlas::ui_content::tests
