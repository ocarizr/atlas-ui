/** @file @brief Recycled widget model contexts retire behavior state without consuming lifetime
 * capacity. */
#include <atlas/scripting/domain.hpp>
#include <gtest/gtest.h>

namespace atlas::scripting::tests
{
/// @brief Releasing a context invalidates old instances and permits a fresh same-name model owner.
TEST(script_contexts, ReleasesModelsBehaviorsAndStaleHandles)
{
    domain runtime;
    ASSERT_TRUE(runtime.register_source({"entry", 1, "@entry.lua", "return {}"}));
    auto model = std::make_shared<mvvm::view_model>(
        mvvm::compile({"entry", {{"counter", std::int64_t{0}}}}));
    std::weak_ptr<mvvm::view_model> weak = model;
    ASSERT_TRUE(runtime.bind_context("cell", model));
    const auto old = runtime.create({"entry", "cell"});
    ASSERT_NE(old.sequence, 0U);
    model.reset();
    ASSERT_TRUE(runtime.release_context("cell"));
    EXPECT_TRUE(weak.expired());
    EXPECT_FALSE(runtime.inspect(old));
    EXPECT_EQ(runtime.inspect().instances, 0);
    for (std::size_t i = 0; i < 300; ++i)
    {
        ASSERT_TRUE(runtime.bind_context(
            "cell", std::make_shared<mvvm::view_model>(mvvm::compile({"entry"}))));
        const auto current = runtime.create({"entry", "cell"});
        ASSERT_NE(current.sequence, 0U);
        EXPECT_NE(current, old);
        ASSERT_TRUE(runtime.release_context("cell"));
    }

    EXPECT_TRUE(runtime.release_context("cell"));
    ASSERT_TRUE(runtime.shutdown());
    EXPECT_TRUE(runtime.release_context("cell"));
}
} // namespace atlas::scripting::tests
