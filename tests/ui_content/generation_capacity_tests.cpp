/** @file @brief Capacity, absence and immutable-source admission boundaries. */
#include <atlas/jobs/job_policy.hpp>
#include <atlas/ui_content/item_generation.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_content::tests
{
namespace
{
/// @brief Exact count expectations independent of host geometry.
struct capacity_case
{
    generation_policy policy; ///< Authored capacity and empty policy.
    std::size_t source;       ///< Reproducible source count.
    std::size_t cells;        ///< Expected logical realization.
};

/// @brief One source/host per capacity case with no shared mutable test state.
class generation_capacity_test : public testing::TestWithParam<capacity_case>
{
};

/// @brief Build a bounded typed source in deterministic application-key order.
mvvm::schema capacity_schema(std::size_t count)
{
    mvvm::definition definition{
        "items", {}, {}, {}, {{"records", {{"value", std::int64_t{0}}}, {}}}};
    for (std::size_t i = 0; i < count; ++i)
    {
        definition.collections[0].items.push_back({i + 1, {std::int64_t{0}}});
    }

    return mvvm::compile(definition);
}
} // namespace

/// @brief Zero, short, exact and excess sources follow the same count contract on a grid.
TEST_P(generation_capacity_test, RealizesExactLogicalCountAndExplicitPresence)
{
    const auto& test = GetParam();
    auto model = std::make_shared<mvvm::view_model>(capacity_schema(test.source));
    const auto collection = model->description().collection("records");
    ui::element_tree tree;
    const auto root = tree.create();
    tree.set_panel(root, ui::grid_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input};
    const auto host = session.add(root, model, collection, {}, test.policy);
    session.synchronize();
    const auto entries = session.entries(host);
    ASSERT_EQ(entries.size(), test.cells);
    EXPECT_EQ(tree.size(), test.cells + 1);
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        EXPECT_EQ(entries[i].item.has_value(), i < test.source);
        const auto& item = entries[i].item;
        if (item)
        {
            EXPECT_EQ(item->key, i + 1);
        }
    }
}

INSTANTIATE_TEST_SUITE_P(
    Counts, generation_capacity_test,
    testing::Values(
        capacity_case{{}, 0, 0}, capacity_case{{}, 5, 5}, capacity_case{{}, 10, 10},
        capacity_case{{}, 12, 12},
        capacity_case{{generation_capacity::fixed, 0, empty_cell_policy::available}, 5, 0},
        capacity_case{{generation_capacity::fixed, 0, empty_cell_policy::explicit_cells}, 5, 0},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::available}, 0, 0},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::available}, 5, 5},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::available}, 10, 10},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::available}, 12, 10},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::explicit_cells}, 0, 10},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::explicit_cells}, 5, 10},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::explicit_cells}, 10, 10},
        capacity_case{{generation_capacity::fixed, 10, empty_cell_policy::explicit_cells}, 12, 10}),
    [](const testing::TestParamInfo<capacity_case>& info)
    {
        const auto& value = info.param;
        const auto policy = value.policy.capacity == generation_capacity::dynamic ? "Dynamic"
                            : value.policy.empty == empty_cell_policy::available  ? "FixedAvailable"
                                                                                  : "FixedExplicit";
        return std::string{policy} + "N" + std::to_string(value.policy.count) + "Source" +
               std::to_string(value.source);
    });

/// @brief Dynamic overflow and cancellation preserve the last complete source publication.
TEST(generation_capacity, AdmissionAndCancellationPermitRetry)
{
    auto model = std::make_shared<mvvm::view_model>(capacity_schema(1));
    const auto collection = model->description().collection("records");
    ui::element_tree tree;
    const auto root = tree.create();
    tree.set_panel(root, ui::vertical_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input, {.max_cells = 1}};
    const auto host = session.add(root, model, collection);
    session.synchronize();
    const auto retained = session.entries(host)[0];
    model->begin_frame(1);
    const std::array insert{mvvm::collection_edit::insert(1, {2, {std::int64_t{0}}})};
    model->submit(collection, insert);
    model->flush();
    EXPECT_THROW(session.synchronize(), std::overflow_error);
    EXPECT_EQ(session.entries(host)[0], retained);
    const std::array remove{mvvm::collection_edit::remove(model->capture(collection).item(1))};
    model->submit(collection, remove);
    model->flush();
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW(session.synchronize(stop.get_token()), jobs::job_cancelled);
    session.synchronize();
    EXPECT_EQ(session.entries(host)[0], retained);
}

/// @brief Read-only captures can be replaced without retaining a mutable model or subscription.
TEST(generation_capacity, ImmutableSourceAndSelectionRetireRemovedGenerations)
{
    const auto schema = capacity_schema(2);
    mvvm::view_model model{schema};
    const auto collection = schema.collection("records");
    const auto source = model.capture(collection);
    ui::element_tree tree;
    const auto root = tree.create();
    tree.set_panel(root, ui::vertical_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input};
    const auto host = session.add(root, schema, collection, source);
    session.synchronize();
    session.select(host, source.item(0), true);
    EXPECT_TRUE(session.selected(host, source.item(0)));
    const auto retired = session.entries(host)[0];
    model.begin_frame(1);
    const std::array edits{mvvm::collection_edit::remove(source.item(0)),
                           mvvm::collection_edit::insert(0, {1, {std::int64_t{0}}})};
    model.submit(collection, edits);
    model.flush();
    session.replace(host, model.capture(collection));
    session.synchronize();
    EXPECT_FALSE(session.accepts(retired));
    EXPECT_FALSE(session.selected(host, source.item(0)));
    EXPECT_FALSE(session.selected(host, model.capture(collection).item(0)));
}

/// @brief An empty capture still has a schema identity and cannot bypass source validation.
TEST(generation_capacity, RejectsForeignEmptyCapture)
{
    const auto schema = capacity_schema(0);
    mvvm::view_model foreign{capacity_schema(0)};
    const auto capture = foreign.capture(foreign.description().collection("records"));
    ui::element_tree tree;
    const auto root = tree.create();
    tree.set_panel(root, ui::vertical_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input};
    EXPECT_THROW((void)session.add(root, schema, schema.collection("records"), capture),
                 std::invalid_argument);
    EXPECT_EQ(tree.size(), 1);
}

/// @brief Hosts invalidate cached presentation only after a successful dirty publication.
TEST(generation_capacity, PublicationRevisionExcludesNoOpsAndCancelledAttempts)
{
    auto model = std::make_shared<mvvm::view_model>(capacity_schema(1));
    const auto collection = model->description().collection("records");
    ui::element_tree tree;
    const auto root = tree.create();
    tree.set_panel(root, ui::vertical_layout{});
    ui::input_session input{tree};
    generation_session session{tree, input};
    (void)session.add(root, model, collection);
    EXPECT_EQ(session.revision(), 0);
    session.synchronize();
    EXPECT_EQ(session.revision(), 1);
    session.synchronize();
    EXPECT_EQ(session.revision(), 1);
    model->begin_frame(1);
    const std::array remove{mvvm::collection_edit::remove(model->capture(collection).item(0))};
    model->submit(collection, remove);
    model->flush();
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW(session.synchronize(stop.get_token()), jobs::job_cancelled);
    EXPECT_EQ(session.revision(), 1);
    session.synchronize();
    EXPECT_EQ(session.revision(), 2);
}
} // namespace atlas::ui_content::tests
