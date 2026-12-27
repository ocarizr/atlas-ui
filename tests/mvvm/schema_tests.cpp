/** @file @brief Scalar defaults, schema identity, validation and thread ownership invariants. */
#include <array>
#include <atlas/mvvm/view_model.hpp>
#include <future>
#include <gtest/gtest.h>
#include <limits>

namespace atlas::mvvm::tests
{
/// @brief Checked compilation preserves the first cause and publishes only complete layouts.
TEST(mvvm_schema, CheckedCompilationSeparatesDefinitionErrorsFromCapacity)
{
    const auto duplicate = try_compile({"model", {{"x", false}, {"x", true}}});
    ASSERT_NE(duplicate.error_if(), nullptr);
    EXPECT_EQ(duplicate.error_if()->code, schema_errc::duplicate_name);
    EXPECT_EQ(duplicate.value_if(), nullptr);
    const auto limited =
        try_compile({"model", {{"x", std::string{"long"}}}}, {.max_text_bytes = 3});
    ASSERT_NE(limited.error_if(), nullptr);
    EXPECT_EQ(limited.error_if()->code, schema_errc::text_limit);
    EXPECT_EQ(limited.value_if(), nullptr);
    const auto valid = try_compile({"model", {{"x", false}}});
    ASSERT_NE(valid.value_if(), nullptr);
    EXPECT_EQ(valid.value_if()->describe().fields.size(), 1U);
}

/// @brief Schema handles can be reused across instances while mutable columns remain isolated.
TEST(mvvm_schema, TypedDefaultsAndSharedSlotsKeepInstancesIndependent)
{
    const auto schema = compile({"hud",
                                 {{"enabled", true},
                                  {"count", std::int64_t{-9}},
                                  {"health", 0.25},
                                  {"title", std::string{"status"}}}});
    view_model first{schema}, second{schema};
    const auto count = schema.field("count");
    EXPECT_EQ(first.boolean(schema.field("enabled")), true);
    EXPECT_EQ(first.integer(count), -9);
    EXPECT_EQ(first.number(schema.field("health")), 0.25);
    EXPECT_EQ(first.text(schema.field("title")), "status");
    first.begin_frame(1);
    first.set(count, std::int64_t{10});
    first.flush();
    EXPECT_EQ(second.integer(count), -9);
    EXPECT_FALSE(first.number(count));
    const auto foreign = compile(schema.describe());
    EXPECT_FALSE(first.integer(foreign.field("count")));
    EXPECT_EQ(schema.field("missing").schema, 0U);
    EXPECT_FALSE(schema.type({schema.identity(), 999}));
}

/// @brief Unknown names have no usable slot even when slot zero exists.
TEST(mvvm_schema, MissingSlotsCannotMutateTheFirstField)
{
    const auto layout = compile({"slots", {{"first", false}}});
    view_model model{layout};
    ASSERT_TRUE(model.begin_frame(1));
    EXPECT_FALSE(model.set(layout.field("missing"), true));
    EXPECT_FALSE(model.read(layout.field("missing")));
    EXPECT_EQ(model.inspect().commands, 0U);
    ASSERT_TRUE(model.flush());
    EXPECT_EQ(model.boolean(layout.field("first")), false);
}

/// @brief Authoring metadata never silently accepts duplicate names or malformed defaults.
TEST(mvvm_schema, RejectsDuplicateNamesInvalidTypesAndUnboundedDefinitions)
{
    EXPECT_FALSE(try_compile({"bad name"}).has_value());
    EXPECT_FALSE(try_compile({"model", {{"x", false}, {"x", true}}}).has_value());
    EXPECT_FALSE(
        try_compile(
            {"model", {}, {{"go", {{"p", value_type::integer}, {"p", value_type::number}}}}})
            .has_value());
    EXPECT_FALSE(
        try_compile({"model", {{"x", std::numeric_limits<double>::infinity()}}}).has_value());
    EXPECT_FALSE(
        try_compile({"model", {{"x", std::string{"long"}}}}, {.max_text_bytes = 3}).has_value());
    EXPECT_FALSE(
        try_compile({"model", {{"x", false}, {"y", true}}}, {.max_fields = 1}).has_value());
    EXPECT_FALSE(try_compile({"model"}, {.max_fields = 0}).has_value());
}

/// @brief Invalid demands leave admission counters and committed state untouched.
TEST(mvvm_schema, RejectsBadDemandsBeforeQueuePublication)
{
    const auto schema =
        compile({"model", {{"x", 0.0}}, {{"go", {{"n", value_type::number}}}}, {{"done"}}});
    view_model model{schema};
    const auto x = schema.field("x");
    EXPECT_FALSE(model.set(x, 1.0));
    model.begin_frame(1);
    EXPECT_FALSE(model.set(x, true));
    EXPECT_FALSE(model.set(x, std::numeric_limits<double>::quiet_NaN()));
    EXPECT_FALSE(model.invoke(schema.action("go")));
    EXPECT_FALSE(model.invoke({schema.identity(), 999}));
    EXPECT_FALSE(model.emit({0, 0}));
    EXPECT_EQ(model.inspect().commands, 0);
    model.flush();
    EXPECT_EQ(model.number(x), 0);
    EXPECT_FALSE(model.begin_frame(1));
}

/// @brief Only immutable schemas may be observed by unrelated worker threads.
TEST(mvvm_schema, ForeignThreadAccessRejectsBeforeMutatingOwnerState)
{
    const auto schema = compile({"model", {{"x", false}}});
    view_model model{schema};
    auto task = std::async(std::launch::async,
                           [&]
                           {
                               EXPECT_EQ(schema.type(schema.field("x")), value_type::boolean);
                               EXPECT_FALSE(model.begin_frame(1));
                               EXPECT_FALSE(model.boolean(schema.field("x")));
                           });
    task.get();
    EXPECT_EQ(model.inspect().frame, 0);
}

/// @brief Invalid Unicode sequences cannot round-trip through XML without changing data.
class invalid_text : public ::testing::TestWithParam<std::string>
{
};

/// @brief Reject malformed, overlong, surrogate and XML-forbidden scalar data.
TEST_P(invalid_text, RejectsInvalidUtf8)
{
    EXPECT_FALSE(try_compile({"model", {{"text", GetParam()}}}).has_value());
}

/// @brief Stable readable case names keep XML and malformed bytes out of test identifiers.
std::string encoding_name(const ::testing::TestParamInfo<std::string>& info)
{
    static constexpr std::array names{"Nul",        "Overlong",  "Surrogate",
                                      "OutOfRange", "Truncated", "XmlNoncharacter"};
    return names.at(info.index);
}

INSTANTIATE_TEST_SUITE_P(encoding, invalid_text,
                         ::testing::Values(std::string{"\0", 1}, std::string{"\xc0\x80", 2},
                                           std::string{"\xed\xa0\x80", 3},
                                           std::string{"\xf4\x90\x80\x80", 4},
                                           std::string{"\xe2\x82", 2},
                                           std::string{"\xef\xbf\xbf", 3}),
                         encoding_name);
} // namespace atlas::mvvm::tests
