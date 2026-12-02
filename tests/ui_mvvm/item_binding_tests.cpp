/** @file @brief Typed item contexts distinguish absent records and reject stale reverse writes. */
#include <atlas/ui_mvvm/item_binding.hpp>
#include <gtest/gtest.h>

namespace atlas::ui_mvvm::tests
{
/// @brief Present fields and explicit absent values use the same checked property conversion.
TEST(ui_item_bindings, ConvertsPresentAndAbsentWithoutInventingIdentity)
{
    const auto schema =
        mvvm::compile({"items", {}, {}, {}, {{"records", {{"width", 4.0}}, {{7, {12.0}}}}}});
    mvvm::view_model model{schema};
    const auto slot = schema.collection("records");
    const auto source = model.capture(slot);
    item_binding binding{schema, slot, {"width", ui::property::width, binding_mode::two_way}, 0.0};
    EXPECT_EQ(std::get<float>(binding.read(source, source.item(0))), 12.f);
    EXPECT_EQ(std::get<float>(binding.read(source, {})), 0.f);
    EXPECT_THROW((item_binding{schema, slot, {"width", ui::property::width}, false}),
                 std::invalid_argument);
}

/// @brief A same-key reinsertion cannot accept a reverse write from the retired insertion.
TEST(ui_item_bindings, ReverseWritesValidateFullCurrentIdentity)
{
    const auto schema =
        mvvm::compile({"items", {}, {}, {}, {{"records", {{"width", 4.0}}, {{7, {12.0}}}}}});
    mvvm::view_model model{schema};
    const auto slot = schema.collection("records");
    const auto old = model.capture(slot).item(0);
    item_binding binding{schema, slot, {"width", ui::property::width, binding_mode::two_way}, 0.0};
    model.begin_frame(1);
    binding.write_back(model, old, 16.f);
    model.flush();
    EXPECT_EQ(model.capture(slot).number(old, schema.item_field(slot, "width")), 16.0);
    const std::array edits{mvvm::collection_edit::remove(old),
                           mvvm::collection_edit::insert(0, {7, {20.0}})};
    model.submit(slot, edits);
    model.flush();
    EXPECT_THROW(binding.write_back(model, old, 1.f), std::invalid_argument);
    EXPECT_THROW(binding.write_back(model, {}, 1.f), std::invalid_argument);
    EXPECT_EQ(
        model.capture(slot).number(model.capture(slot).item(0), schema.item_field(slot, "width")),
        20.0);
}
} // namespace atlas::ui_mvvm::tests
