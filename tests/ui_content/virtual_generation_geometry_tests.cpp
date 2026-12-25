/** @file @brief Virtual windows preserve ordinary heterogeneous nested-widget layout geometry. */
#include <atlas/jobs/job_system.hpp>
#include <atlas/ui/layout_engine.hpp>
#include <atlas/ui_content/item_generation.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
/// @brief Compare fixed and typed varying extents using a fully constructed ordinary reference.
class virtual_generation_geometry : public testing::TestWithParam<bool>
{
};

/// @brief Virtual placement matches ordinary authored vertical layout at the same logical offset.
TEST_P(virtual_generation_geometry, MatchesFullyRealizedOrdinaryCells)
{
    mvvm::definition definition{"items", {}, {}, {}, {{"records", {{"height", 10.0}}, {}}}};
    for (std::size_t i = 0; i < 100; ++i)
    {
        definition.collections[0].items.push_back({i + 1, {10.0 + static_cast<double>(i % 3)}});
    }

    const auto schema = mvvm::compile(definition);
    auto model = std::make_shared<mvvm::view_model>(schema);
    const auto collection = schema.collection("records");
    const auto field = schema.item_field(collection, "height");
    const auto source = model->capture(collection);
    ui::element_tree tree;
    ui::element_tree reference;
    const auto host = tree.create();
    const auto ordinary = reference.create();
    tree.set_panel(host, ui::scroll_layout{});
    reference.set_panel(ordinary, ui::scroll_layout{});
    const auto content = reference.create(ordinary);
    reference.set_panel(content, ui::vertical_layout{});
    std::vector<ui::element_handle> roots;
    roots.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i)
    {
        const auto root = reference.create(content);
        auto style = reference.layout(root);
        const auto extent = source.number(source.item(i), field);
        ASSERT_TRUE(extent.has_value());
        style.intrinsic = {20, GetParam() ? static_cast<float>(*extent) : 10.f};
        reference.set_layout(root, style);
        roots.push_back(root);
    }

    ui::input_session input{tree};
    generation_session session{tree, input, {.max_cells = 10}};
    generation_policy policy;
    policy.virtualization = GetParam()
                                ? generation_virtualization{.height_field = "height", .overscan = 1}
                                : generation_virtualization{.height = 10, .overscan = 1};
    const auto id =
        session.add(host, model, collection,
                    {.refresh =
                         [&field, varying = GetParam()](entry_context& context)
                     {
                         auto style = context.tree().layout(context.root());
                         const auto extent = context.source().number(*context.item(), field);
                         ASSERT_TRUE(extent.has_value());
                         style.intrinsic = {20, varying ? static_cast<float>(*extent) : 10.f};
                         context.tree().set_layout(context.root(), style);
                     }},
                    policy);
    session.set_viewport(id, {.height = 35});
    jobs::job_system workers{2};
    ui::layout_engine layout{workers.dispatcher()};
    for (const auto offset : {0.f, 17.f, 100.f, 10000.f})
    {
        auto scroll = std::get<ui::scroll_layout>(tree.panel(host));
        scroll.offset.y = offset;
        tree.set_panel(host, scroll);
        reference.set_panel(ordinary, scroll);
        session.synchronize();
        const auto actual = layout.update(tree, {0, 0, 100, 35});
        const auto expected = layout.update(reference, {0, 0, 100, 35});
        const auto stats = session.statistics(id);
        const auto a_scroll = actual.find_scroll(host);
        const auto b_scroll = expected.find_scroll(ordinary);
        if (!a_scroll || !b_scroll)
        {
            FAIL() << "Missing scroll geometry";
            return;
        }

        EXPECT_EQ(a_scroll->extent, b_scroll->extent);
        EXPECT_EQ(a_scroll->offset, b_scroll->offset);
        for (std::size_t i = 0; i < session.entries(id).size(); ++i)
        {
            const auto a = actual.find(session.entries(id)[i].root);
            const auto b = expected.find(roots[stats.first + i]);
            if (!a || !b)
            {
                FAIL() << "Missing ordinary or virtual widget geometry";
                return;
            }

            EXPECT_EQ(a->bounds, b->bounds);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Extents, virtual_generation_geometry, testing::Bool(),
                         [](const testing::TestParamInfo<bool>& info)
                         {
                             return info.param ? "Variable" : "Fixed";
                         });
} // namespace atlas::ui_content::tests
