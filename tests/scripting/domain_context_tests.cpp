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
    runtime.register_source({"entry", 1, "@entry.lua", "return {}"});
    auto model = std::make_shared<mvvm::view_model>(
        mvvm::compile({"entry", {{"counter", std::int64_t{0}}}}));
    std::weak_ptr<mvvm::view_model> weak = model;
    runtime.bind_context("cell", model);
    const auto old = runtime.create({"entry", "cell"});
    model.reset();
    runtime.release_context("cell");
    EXPECT_TRUE(weak.expired());
    EXPECT_THROW((void)runtime.inspect(old), std::invalid_argument);
    EXPECT_EQ(runtime.inspect().instances, 0);
    for (std::size_t i = 0; i < 300; ++i)
    {
        runtime.bind_context("cell", std::make_shared<mvvm::view_model>(mvvm::compile({"entry"})));
        const auto current = runtime.create({"entry", "cell"});
        EXPECT_NE(current, old);
        runtime.release_context("cell");
    }

    EXPECT_NO_THROW(runtime.release_context("cell"));
    runtime.shutdown();
    EXPECT_NO_THROW(runtime.release_context("cell"));
}
} // namespace atlas::scripting::tests
