/** @file @brief Typed native actions stage demands and conditions cannot mutate model state. */
#include <array>
#include <atlas/scripting/callables.hpp>
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Metadata-backed native functions bind once and preserve exact scalar argument types.
TEST(callable_registry, InvokesNativeActionWithDeferredModelWrites)
{
    const auto model =
        std::make_shared<mvvm::view_model>(mvvm::compile({"hud", {{"xp", std::int64_t{0}}}}));
    domain scripts;
    ASSERT_TRUE(scripts.bind_context("hud", model));
    ASSERT_TRUE(scripts.register_action(
        {"project", callable_origin_kind::project},
        {.id = "project.gain",
         .label = "Gain",
         .category = "Progress",
         .parameters = {{"amount", mvvm::value_type::integer}}},
        [](action_context& context, std::span<const mvvm::value> arguments)
        {
            const auto xp = context.get("xp");
            if (!xp)
            {
                FAIL() << "Expected xp";
            }

            EXPECT_TRUE(context.set("xp", std::get<std::int64_t>(*xp) +
                                              std::get<std::int64_t>(arguments[0])));
        }));
    const auto binding = scripts.bind_callable("project.gain", "hud");
    model->begin_frame(1);
    ASSERT_TRUE(scripts.begin_frame(1));
    const std::array<mvvm::value, 1> arguments{std::int64_t{5}};
    ASSERT_TRUE(scripts.invoke_action(binding, arguments));
    EXPECT_EQ(model->integer(model->description().field("xp")), 0);
    model->flush();
    EXPECT_EQ(model->integer(model->description().field("xp")), 5);
    EXPECT_EQ(scripts.inspect().interpreters, 0U);
}
} // namespace atlas::scripting::tests
