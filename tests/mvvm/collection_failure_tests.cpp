/** @file @brief Collection schema validation, stale identity and typed admission failures. */
#include <atlas/mvvm/view_model.hpp>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::mvvm::tests
{
namespace
{
/// @brief One keyed record with integer and text fields for typed failure scenarios.
definition inventory()
{
    definition result{"inventory"};
    result.collections.push_back({"items",
                                  {{"count", std::int64_t{0}}, {"title", std::string{}}},
                                  {{10, {std::int64_t{1}, std::string{"book"}}}}});
    return result;
}
} // namespace

/// @brief A late duplicate-key error rolls back the entire candidate and admission counters.
TEST(mvvm_collections, InvalidBatchPreservesEarlierQueueAndCounters)
{
    const auto schema = compile(inventory());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema};
    model.begin_frame(1);
    const auto item = model.capture(slot).item(0);
    const std::vector earlier{collection_edit::set(item, count, std::int64_t{2})};
    model.submit(slot, earlier);
    const std::vector invalid{collection_edit::set(item, count, std::int64_t{3}),
                              collection_edit::insert(1, {10, {std::int64_t{4}, std::string{}}})};
    EXPECT_THROW(model.submit(slot, invalid), std::invalid_argument);
    EXPECT_EQ(model.inspect().commands, 1);
    EXPECT_EQ(model.capture(slot).integer(item, count), 1);
    model.flush();
    EXPECT_EQ(model.capture(slot).integer(item, count), 2);
}

/// @brief Reusing a key creates a new generation and cannot alias another model instance.
TEST(mvvm_collections, ReinsertionNeverRevivesRemovedOrForeignHandles)
{
    const auto schema = compile(inventory());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema}, another{schema};
    const auto old = model.capture(slot).item(0);
    model.begin_frame(1);
    const std::vector edits{collection_edit::remove(old),
                            collection_edit::insert(0, {10, {std::int64_t{9}, std::string{}}})};
    model.submit(slot, edits);
    model.flush();
    const auto current = model.capture(slot);
    EXPECT_NE(current.item(0), old);
    EXPECT_EQ(current.item(0).key, old.key);
    EXPECT_THROW(current.read(old, count), std::invalid_argument);
    EXPECT_THROW(another.capture(slot).read(current.item(0), count), std::invalid_argument);
    const std::vector stale{collection_edit::remove(old)};
    EXPECT_THROW(model.submit(slot, stale), std::invalid_argument);
    EXPECT_THROW(model.capture(compile(inventory()).collection("items")), std::invalid_argument);
}

/// @brief Type, text and layout validation reject writes without consuming admission.
TEST(mvvm_collections, RejectsWrongTypesNonfiniteTextAndForgedFields)
{
    const auto schema = compile(inventory());
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema};
    const auto item = model.capture(slot).item(0);
    model.begin_frame(1);
    const std::vector wrong{collection_edit::set(item, count, true)};
    EXPECT_THROW(model.submit(slot, wrong), std::invalid_argument);
    const std::vector short_record{collection_edit::replace(item, {std::int64_t{1}})};
    EXPECT_THROW(model.submit(slot, short_record), std::invalid_argument);
    const std::vector forged{collection_edit::set(item, {slot, 99}, std::int64_t{1})};
    EXPECT_THROW(model.submit(slot, forged), std::invalid_argument);
    const std::vector bad_text{
        collection_edit::set(item, schema.item_field(slot, "title"), std::string{"\xff"})};
    EXPECT_THROW(model.submit(slot, bad_text), std::invalid_argument);
    EXPECT_EQ(model.inspect().commands, 0);
    EXPECT_THROW(model.capture(slot).boolean(item, count), std::bad_variant_access);
}

/// @brief Empty and maximum default item counts retain each supported scalar type.
TEST(mvvm_collections, EmptyAndLargeSnapshotsAndAllScalarTypes)
{
    definition source{"large"};
    source.collections.push_back(
        {"items", {{"b", false}, {"i", std::int64_t{0}}, {"n", 0.0}, {"t", std::string{}}}});
    const auto empty_schema = compile(source);
    view_model empty{empty_schema};
    EXPECT_EQ(empty.capture(empty_schema.collection("items")).size(), 0);
    for (std::uint64_t i = 1; i <= 4096; ++i)
    {
        source.collections[0].items.push_back(
            {i, {true, static_cast<std::int64_t>(i), 0.5, std::string{"x"}}});
    }

    const auto schema = compile(source);
    const auto slot = schema.collection("items");
    view_model model{schema};
    const auto view = model.capture(slot);
    EXPECT_EQ(view.size(), 4096);
    const auto last = view.find(4096);
    EXPECT_TRUE(view.boolean(last, schema.item_field(slot, "b")));
    EXPECT_EQ(view.integer(last, schema.item_field(slot, "i")), 4096);
    EXPECT_DOUBLE_EQ(view.number(last, schema.item_field(slot, "n")), 0.5);
    EXPECT_EQ(view.text(last, schema.item_field(slot, "t")), "x");
    EXPECT_THROW(view.item(4096), std::out_of_range);
    EXPECT_THROW(view.find(0), std::invalid_argument);
}

/// @brief Compilation rejects malformed layouts, record identities and unsupported limits.
TEST(mvvm_collection_schema, RejectsDuplicateZeroKeysWrongTypesAndLimits)
{
    auto source = inventory();
    source.collections[0].items.push_back(source.collections[0].items[0]);
    EXPECT_THROW((void)compile(source), std::invalid_argument);
    source.collections[0].items.pop_back();
    source.collections[0].items[0].key = 0;
    EXPECT_THROW((void)compile(source), std::invalid_argument);
    source.collections[0].items[0].key = 1;
    source.collections[0].items[0].fields[0] = true;
    EXPECT_THROW((void)compile(source), std::invalid_argument);
    source = inventory();
    source.collections[0].fields.push_back(source.collections[0].fields[0]);
    EXPECT_THROW((void)compile(source), std::invalid_argument);
    source = inventory();
    source.collections.push_back(source.collections[0]);
    EXPECT_THROW((void)compile(source), std::invalid_argument);
    EXPECT_THROW((void)compile(inventory(), {.max_collection_values = 1}), std::overflow_error);
    EXPECT_THROW((void)compile(inventory(), {.max_collection_items = 0}), std::invalid_argument);
}
} // namespace atlas::mvvm::tests
