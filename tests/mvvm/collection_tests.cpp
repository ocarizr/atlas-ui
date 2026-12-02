/** @file @brief Keyed collection transactions preserve immutable captured state. */
#include <array>
#include <atlas/mvvm/view_model.hpp>
#include <gtest/gtest.h>

namespace atlas::mvvm::tests
{
/// @brief Old captures preserve values while committed ordering and membership change.
TEST(mvvm_collections, CapturesRetainValuesAndIdentityAcrossReorderAndRemoval)
{
    definition source{"inventory"};
    source.collections.push_back({"items",
                                  {{"count", std::int64_t{0}}},
                                  {{10, {std::int64_t{1}}}, {20, {std::int64_t{2}}}}});
    const auto schema = compile(source);
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    view_model model{schema};
    const auto before = model.capture(slot);
    EXPECT_EQ(before.collection(), slot);
    const auto first = before.item(0);
    model.begin_frame(1);
    const std::vector edits{collection_edit::move(first, 1),
                            collection_edit::set(first, count, std::int64_t{9})};
    model.submit(slot, edits);
    EXPECT_EQ(model.capture(slot).integer(first, count), 1);
    model.flush();
    const auto after = model.capture(slot);
    EXPECT_EQ(after.item(1), first);
    EXPECT_EQ(after.integer(first, count), 9);
    EXPECT_EQ(before.integer(first, count), 1);
    const std::vector remove{collection_edit::remove(first)};
    model.submit(slot, remove);
    model.flush();
    EXPECT_THROW(model.capture(slot).read(first, count), std::invalid_argument);
    EXPECT_EQ(after.integer(first, count), 9);
}

/// @brief Reordering preserves each record's complete flat typed payload.
class collection_reorder : public ::testing::TestWithParam<std::pair<std::size_t, std::size_t>>
{
};

/// @brief Moves in both directions preserve identity, text and numeric field alignment.
TEST_P(collection_reorder, PreservesRecordValues)
{
    definition source{"inventory"};
    source.collections.push_back({"items",
                                  {{"count", std::int64_t{0}}, {"label", std::string{}}},
                                  {{1, {std::int64_t{10}, std::string{"one"}}},
                                   {2, {std::int64_t{20}, std::string{"two"}}},
                                   {3, {std::int64_t{30}, std::string{"three"}}}}});
    const auto schema = compile(source);
    const auto slot = schema.collection("items");
    const auto count = schema.item_field(slot, "count");
    const auto label = schema.item_field(slot, "label");
    view_model model{schema};
    const auto before = model.capture(slot);
    const auto [from, to] = GetParam();
    const auto item = before.item(from);
    model.begin_frame(1);
    const std::array edits{collection_edit::move(item, to)};
    model.submit(slot, edits);
    model.flush();
    const auto after = model.capture(slot);
    EXPECT_EQ(after.item(to), item);
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        const auto original = before.item(i);
        EXPECT_EQ(after.integer(original, count), before.integer(original, count));
        EXPECT_EQ(after.text(original, label), before.text(original, label));
    }
}

/// @brief Include end-to-start, start-to-end, adjacent and unchanged positions.
constexpr std::array reorder_positions{
    std::pair<std::size_t, std::size_t>{0, 2}, std::pair<std::size_t, std::size_t>{2, 0},
    std::pair<std::size_t, std::size_t>{1, 2}, std::pair<std::size_t, std::size_t>{1, 1}};
INSTANTIATE_TEST_SUITE_P(positions, collection_reorder, ::testing::ValuesIn(reorder_positions));

/// @brief Key-only collections support structural edits without scalar payload storage.
TEST(mvvm_collections, EmptyLayoutsSupportInsertionReorderingAndRemoval)
{
    definition source{"keys"};
    source.collections.push_back({"items"});
    const auto schema = compile(source);
    const auto slot = schema.collection("items");
    view_model model{schema};
    model.begin_frame(1);
    const std::array insert{collection_edit::insert(0, {1}), collection_edit::insert(0, {2})};
    model.submit(slot, insert);
    model.flush();
    const auto before = model.capture(slot);
    const auto first = before.find(2);
    const auto second = before.find(1);
    const std::array edits{collection_edit::move(second, 0), collection_edit::remove(first)};
    model.submit(slot, edits);
    model.flush();
    EXPECT_EQ(model.capture(slot).size(), 1);
    EXPECT_EQ(model.capture(slot).item(0), second);
    EXPECT_EQ(before.size(), 2);
}
} // namespace atlas::mvvm::tests
